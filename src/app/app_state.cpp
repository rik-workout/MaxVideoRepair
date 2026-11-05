#include "app_state.h"

#include <chrono>
#include <fstream>
#include <map>
#include <set>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <shlobj.h>
#include <windows.h>

#include "../version.h"

namespace app {

namespace {

const std::chrono::steady_clock::time_point kStart = std::chrono::steady_clock::now();

bool isVideoFile(const fs::path& p) {
    std::wstring e = p.extension().wstring();
    for (auto& c : e) c = wchar_t(towlower(c));
    static const wchar_t* const kExt[] = {L".mp4", L".mov", L".m4v", L".3gp", L".mkv", L".webm", L".ts", L".m2ts", L".mts", L".m2t", L".flv", L".avi", L".insv", L".lrv"};
    for (const auto* x : kExt) {
        if (e == x) return true;
    }
    return false;
}

fs::path settingsDirImpl() {
    wchar_t buf[MAX_PATH * 2] = {};
    fs::path d;
    // A separate settings folder for automated checks, so that they do not touch the user's settings.
    if (GetEnvironmentVariableW(L"MAXVIDEOREPAIR_SETTINGS_DIR", buf, MAX_PATH * 2) > 0) d = fs::path(buf);
    else if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, buf))) d = fs::path(buf) / L"MaxVideoRepair";
    else d = fs::temp_directory_path() / L"MaxVideoRepair";
    std::error_code ec;
    fs::create_directories(d, ec);
    return d;
}

// Folders of results must not come back in as input when a parent folder is added.
bool isOutputFolder(const fs::path& p) { return isOutputFolderName(p.filename().wstring()); }

std::string codecName(const TrackInfo& v) {
    return videoCodecName(v.video.codec, v.fourcc);
}

// The name of the source program, judged by the file's layout: only to make the list clearer to a person.
std::string guessOrigin(const MovieInfo& m) {
    const std::string name = pathUtf8(m.path.filename());
    if (name.rfind("Camo Studio", 0) == 0) return "Camo Studio";
    if (m.writer.rfind("OBS", 0) == 0) return "OBS";
    if (m.writer.find("clipchamp") != std::string::npos) return "Clipchamp";
    if (m.writer.find("iVCam") != std::string::npos) return "iVCam";
    if (!m.inband.x264Version.empty()) return "x264";
    if (m.topLayout.find("uuid") != std::string::npos) return tr(S::OriginWindows);
    if (m.brand == "qt  ") return "iPhone";
    if (!m.writer.empty()) return m.writer;
    return "";
}

} // namespace

fs::path settingsDir() { return settingsDirImpl(); }

void initLanguage() {
    std::ifstream in(settingsDir() / L"settings.txt");
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("language=", 0) == 0 && line.size() > 9) {
            setLanguage(line.substr(9));
            return;
        }
    }
    setLanguage(systemLanguage());
}

double App::now() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - kStart).count();
}

App::App() {
    ffmpeg_ = findFfmpeg();
    loadSettings();
    outputDir_ = settings_.outputDir;
    parallelLimit_ = settings_.parallel;
    // The previous version keeps running for a moment after an update, so its files are removed a little later.
    threads_.emplace_back([this] {
        for (int i = 0; i < 40 && !stop_.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (!stop_.load()) removeUpdateLeftovers();
    });
    threads_.emplace_back([this] { probeThread(); });
    threads_.emplace_back([this] { probeThread(); });
    threads_.emplace_back([this] { thumbThread(); });
    for (int i = 0; i < 8; ++i) threads_.emplace_back([this] { repairThread(); });
}

App::~App() {
    saveSettings();
    stop_ = true;
    updateCancel_ = true;
    joinUpdateThread();
    {
        std::lock_guard<std::mutex> a(repairM_);
        for (auto& it : repairQueue_) it->cancel = true;
    }
    for (auto& it : broken_) it->cancel = true;
    probeCv_.notify_all();
    repairCv_.notify_all();
    thumbCv_.notify_all();
    for (auto& t : threads_) t.join();
    cleanupTempDirectory();
}

void App::toast(const std::string& s) {
    std::lock_guard<std::mutex> lk(toastM_);
    toast_ = s;
}

std::string App::takeToast() {
    std::lock_guard<std::mutex> lk(toastM_);
    std::string s;
    s.swap(toast_);
    return s;
}

void App::addPaths(const std::vector<fs::path>& paths, Intent intent) {
    {
        std::lock_guard<std::mutex> lk(probeM_);
        for (const auto& p : paths) {
            probeQueue_.push_back(ProbeTask{p, intent});
            ++indexing_;
        }
    }
    probeCv_.notify_all();
}

void App::probeThread() {
    while (true) {
        ProbeTask task;
        {
            std::unique_lock<std::mutex> lk(probeM_);
            probeCv_.wait(lk, [&] { return stop_.load() || !probeQueue_.empty(); });
            if (stop_) return;
            task = probeQueue_.front();
            probeQueue_.pop_front();
        }
        std::error_code ec;
        if (fs::is_directory(task.path, ec)) {
            // A folder expands into files. The folder itself is already counted in indexing_, so it is subtracted at the end.
            std::vector<ProbeTask> found;
            for (auto it = fs::recursive_directory_iterator(task.path, fs::directory_options::skip_permission_denied, ec);
                 !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                std::error_code e2;
                if (it->is_directory(e2) && isOutputFolder(it->path())) {
                    it.disable_recursion_pending();
                    continue;
                }
                if (it->is_regular_file(e2) && isVideoFile(it->path())) found.push_back(ProbeTask{it->path(), task.intent});
            }
            if (found.empty()) toast(trf(S::ToastNoVideosInFolder, pathUtf8(task.path.filename()).c_str()));
            {
                std::lock_guard<std::mutex> lk(probeM_);
                for (auto& f : found) {
                    probeQueue_.push_back(std::move(f));
                    ++indexing_;
                }
            }
            --indexing_;
            probeCv_.notify_all();
            continue;
        }
        if (!isVideoFile(task.path)) {
            toast(trf(S::ToastNotVideo, pathUtf8(task.path.filename()).c_str()));
            --indexing_;
            continue;
        }
        std::shared_ptr<const MovieInfo> info;
        try {
            info = std::make_shared<const MovieInfo>(probeMovie(task.path));
        } catch (const std::exception&) {
            // For example, out of memory on a damaged index. The other files must not suffer from it.
            toast(trf(S::ToastCannotOpen, pathUtf8(task.path.filename()).c_str()));
            --indexing_;
            continue;
        }
        {
            std::lock_guard<std::mutex> lk(probeM_);
            probeDone_.push_back(ProbeDone{std::move(info), task.intent});
        }
        --indexing_;
    }
}

void App::acceptProbe(ProbeDone&& d) {
    const auto& info = d.info;
    for (const auto& b : broken_) {
        if (b->path == info->path) return;
    }
    for (const auto& s : sources_) {
        if (s->path == info->path) return;
    }
    if (!info->readable) {
        toast(trf(S::ToastCannotOpen, pathUtf8(info->path.filename()).c_str()));
        return;
    }

    // The file's state decides where it goes: this way the lists cannot get mixed up.
    bool asSource = info->healthy;
    if (asSource) {
        if (d.intent == Intent::Broken) toast(trf(S::ToastHealthyToSources, pathUtf8(info->path.filename()).c_str()));
        sources_.push_back(info);
        ++sourcesVersion_;
        groupsDirty_ = true;
        return;
    }
    // MKV, TS, FLV, AVI: the layout does not show whether such a file is broken, and it cannot serve as a sample.
    // So they only enter the repair list if the person put them in the broken list.
    if (!info->otherContainer.empty() && d.intent != Intent::Broken) {
        ++skippedOther_;
        return;
    }
    if (d.intent == Intent::Source) toast(trf(S::ToastBrokenToRepair, pathUtf8(info->path.filename()).c_str()));
    auto item = std::make_shared<BrokenItem>();
    item->id = nextId_++;
    item->path = info->path;
    item->info = info;
    broken_.push_back(std::move(item));
}

void App::rebuildGroups() {
    std::map<u64, bool> wasOpen;
    for (const auto& g : groups_) wasOpen[g.key] = g.open;
    groups_.clear();
    std::map<u64, size_t> index;
    for (const auto& s : sources_) {
        const u64 key = settingsKey(*s);
        auto it = index.find(key);
        if (it == index.end()) {
            SourceGroup g;
            g.key = key;
            g.open = wasOpen.count(key) ? wasOpen[key] : false;
            const TrackInfo* v = s->videoTrack();
            const TrackInfo* a = s->audioTrack();
            if (v) {
                double fps = v->seconds() > 0 ? v->sampleCount / v->seconds() : 0;
                g.title = trf(S::GroupFps, v->video.width, v->video.height, codecName(*v).c_str(), fps);
            } else {
                g.title = tr(S::GroupNoVideo);
            }
            std::string origin = guessOrigin(*s);
            if (a) {
                const std::string audio = trf(S::GroupAudio, audioCodecName(*a).c_str(), a->audioRate / 1000);
                g.subtitle = origin.empty() ? audio : origin + " · " + audio;
            } else {
                const std::string none = tr(S::GroupNoAudio);
                g.subtitle = origin.empty() ? none : origin + " · " + none;
            }
            index[key] = groups_.size();
            groups_.push_back(std::move(g));
            it = index.find(key);
        }
        groups_[it->second].files.push_back(s);
    }
    std::stable_sort(groups_.begin(), groups_.end(), [](const SourceGroup& a, const SourceGroup& b) { return a.files.size() > b.files.size(); });
    std::lock_guard<std::mutex> lk(poolM_);
    sourcePool_ = sources_;
}

void App::pump() {
    std::vector<ProbeDone> done;
    {
        std::lock_guard<std::mutex> lk(probeM_);
        done.swap(probeDone_);
    }
    if (!done.empty()) {
        for (auto& d : done) acceptProbe(std::move(d));
        if (skippedOther_ > 0 && indexing_.load() == 0) {
            toast(trf(S::ToastSkippedOther, skippedOther_));
            skippedOther_ = 0;
        }
        std::stable_sort(broken_.begin(), broken_.end(), [](const BrokenPtr& a, const BrokenPtr& b) { return a->path.filename() < b->path.filename(); });
        std::stable_sort(sources_.begin(), sources_.end(), [](const MoviePtr& a, const MoviePtr& b) { return a->path.filename() < b->path.filename(); });
    }
    if (groupsDirty_) {
        groupsDirty_ = false;
        rebuildGroups();
    }
    parallelLimit_ = settings_.parallel;

    // Preliminary matching, a little at a time, so that thousands of samples do not slow down the interface.
    if (!broken_.empty()) {
        for (int step = 0; step < 3; ++step) {
            rankCursor_ = (rankCursor_ + 1) % broken_.size();
            auto& b = broken_[rankCursor_];
            if (b->rankedForVersion != sourcesVersion_) {
                b->ranking = rankCandidates(*b->info, sources_, &hints_);
                if (b->ranking.size() > 40) b->ranking.resize(40);
                b->rankedForVersion = sourcesVersion_;
            }
        }
    }
    repairCv_.notify_all();
}

void App::startOne(const BrokenPtr& item) {
    {
        std::lock_guard<std::mutex> lk(item->m);
        if (item->outcome.status == RepairStatus::Working) return;
        item->outcome = RepairOutcome{};
        item->stage = tr(S::StatusQueued);
    }
    if (item->queued.exchange(true)) return;
    item->cancel = false;
    item->progress = 0.f;
    {
        std::lock_guard<std::mutex> lk(repairM_);
        repairQueue_.push_back(item);
    }
    repairCv_.notify_all();
}

void App::startAll() {
    for (const auto& b : broken_) {
        RepairStatus st = b->status();
        if (st == RepairStatus::Pending || st == RepairStatus::Failed || st == RepairStatus::Cancelled) {
            if (!b->queued.load()) startOne(b);
        }
    }
}

void App::cancelOne(const BrokenPtr& item) {
    item->cancel = true;
    std::lock_guard<std::mutex> lk(repairM_);
    auto it = std::find(repairQueue_.begin(), repairQueue_.end(), item);
    if (it != repairQueue_.end()) {
        repairQueue_.erase(it);
        item->queued = false;
        std::lock_guard<std::mutex> l2(item->m);
        item->outcome.status = RepairStatus::Cancelled;
        item->outcome.message = tr(S::Cancelled);
        item->stage.clear();
    }
}

void App::cancelAll() {
    for (const auto& b : broken_) cancelOne(b);
}

int App::queuedRepairs() const {
    std::lock_guard<std::mutex> lk(const_cast<std::mutex&>(repairM_));
    return int(repairQueue_.size());
}

void App::repairThread() {
    while (true) {
        BrokenPtr item;
        {
            std::unique_lock<std::mutex> lk(repairM_);
            repairCv_.wait(lk, [&] {
                return stop_.load() || (!repairQueue_.empty() && active_.load() < parallelLimit_.load());
            });
            if (stop_) return;
            item = repairQueue_.front();
            repairQueue_.pop_front();
            ++active_;
        }
        runRepair(item);
        --active_;
        item->queued = false;
        repairCv_.notify_all();
    }
}

void App::runRepair(const BrokenPtr& item) {
    RepairOptions opt;
    opt.ffmpeg = ffmpeg_;
    {
        std::lock_guard<std::mutex> lk(outputM_);
        opt.outputDir = outputDir_;
    }
    {
        std::lock_guard<std::mutex> lk(item->m);
        opt.forcedReference = item->forcedReference;
    }

    std::vector<MoviePtr> pool;
    {
        std::lock_guard<std::mutex> lk(poolM_);
        pool = sourcePool_;
    }

    RepairOutcome local;
    std::string lastStage;
    TaskControl ctl;
    ctl.cancel = &item->cancel;
    ctl.onProgress = [&](double p, const std::string& s) {
        item->progress = float(p);
        // The live candidate list is updated only when the stage changes: copying it is not free.
        if (s != lastStage) {
            lastStage = s;
            std::lock_guard<std::mutex> lk(item->m);
            item->stage = s;
            item->outcome = local;
            item->outcome.status = RepairStatus::Working;
        }
    };
    {
        std::lock_guard<std::mutex> lk(item->m);
        item->outcome.status = RepairStatus::Working;
        item->startedAt = now();
    }
    try {
        repairFile(*item->info, pool, opt, &hints_, ctl, local);
    } catch (const std::exception& e) {
        // Each video is on its own: an error in one must not take down the whole program and the other repairs.
        local.status = RepairStatus::Failed;
        local.message = trf(S::ErrUnexpected, e.what());
    }
    {
        std::lock_guard<std::mutex> lk(item->m);
        item->outcome = local;
        item->stage.clear();
        item->finishedAt = now();
    }
    item->progress = 1.f;
}

void App::removeBroken(u64 id) {
    for (size_t i = 0; i < broken_.size(); ++i) {
        if (broken_[i]->id == id) {
            if (broken_[i]->status() == RepairStatus::Working) return;
            cancelOne(broken_[i]);
            broken_.erase(broken_.begin() + std::ptrdiff_t(i));
            return;
        }
    }
}

void App::removeFinished() {
    broken_.erase(std::remove_if(broken_.begin(), broken_.end(), [](const BrokenPtr& b) {
        RepairStatus s = b->status();
        return s == RepairStatus::Done || s == RepairStatus::DoneWithWarnings;
    }), broken_.end());
}

void App::clearBroken() {
    cancelAll();
    broken_.erase(std::remove_if(broken_.begin(), broken_.end(), [](const BrokenPtr& b) {
        return b->status() != RepairStatus::Working;
    }), broken_.end());
}

void App::removeSource(const fs::path& p) {
    sources_.erase(std::remove_if(sources_.begin(), sources_.end(), [&](const MoviePtr& s) { return s->path == p; }), sources_.end());
    ++sourcesVersion_;
    rebuildGroups();
}

void App::clearSources() {
    sources_.clear();
    ++sourcesVersion_;
    rebuildGroups();
}

void App::moveToBroken(const MoviePtr& source) {
    auto item = std::make_shared<BrokenItem>();
    item->id = nextId_++;
    item->path = source->path;
    item->info = source;
    broken_.push_back(std::move(item));
    removeSource(source->path);
}

void App::requestThumbnail(const fs::path& path) {
    {
        std::lock_guard<std::mutex> lk(thumbM_);
        thumbQueue_.clear();
        thumbQueue_.push_back(path);
    }
    thumbCv_.notify_all();
}

bool App::takeThumbnail(Thumbnail& out) {
    std::lock_guard<std::mutex> lk(thumbM_);
    if (thumbDone_.empty()) return false;
    out = std::move(thumbDone_.back());
    thumbDone_.clear();
    return true;
}

void App::thumbThread() {
    while (true) {
        fs::path p;
        {
            std::unique_lock<std::mutex> lk(thumbM_);
            thumbCv_.wait(lk, [&] { return stop_.load() || !thumbQueue_.empty(); });
            if (stop_) return;
            p = thumbQueue_.front();
            thumbQueue_.pop_front();
        }
        Thumbnail t;
        t.width = 480;
        t.height = 270;
        t.forPath = p;
        if (grabThumbnail(ffmpeg_, p, 1.0, t.width, t.height, t.rgba) || grabThumbnail(ffmpeg_, p, 0.0, t.width, t.height, t.rgba)) {
            std::lock_guard<std::mutex> lk(thumbM_);
            thumbDone_.push_back(std::move(t));
        }
    }
}

void App::loadSettings() {
    fs::path dir = settingsDir();
    std::ifstream in(dir / L"settings.txt");
    std::string line;
    while (std::getline(in, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "output") settings_.outputDir = fs::path(fromUtf8(v));
        else if (k == "language") settings_.language = v;
        else if (k == "parallel") settings_.parallel = std::clamp(atoi(v.c_str()), 1, 8);
        else if (k == "remember") settings_.rememberSources = v != "0";
    }
    if (settings_.rememberSources) {
        std::ifstream s(dir / L"sources.txt");
        std::vector<fs::path> paths;
        while (std::getline(s, line)) {
            std::error_code ec;
            fs::path p(fromUtf8(line));
            if (!line.empty() && fs::exists(p, ec)) paths.push_back(p);
        }
        if (!paths.empty()) addPaths(paths, Intent::Source);
    }
}

void App::setOutputDir(const fs::path& dir) {
    settings_.outputDir = dir;
    std::lock_guard<std::mutex> lk(outputM_);
    outputDir_ = dir;
}

void App::setLanguageChoice(const std::string& code) {
    settings_.language = code;
    setLanguage(code);
    // Group titles are stored as ready text.
    groupsDirty_ = true;
}

void App::setUpdateView(const UpdateView& v) {
    std::lock_guard<std::mutex> lk(updateM_);
    update_ = v;
}

UpdateView App::updateView() const {
    std::lock_guard<std::mutex> lk(updateM_);
    return update_;
}

void App::joinUpdateThread() {
    if (updateThread_.joinable()) updateThread_.join();
}

void App::checkForUpdates() {
    if (updateRunning_.exchange(true)) return;
    joinUpdateThread();
    updateCancel_ = false;
    UpdateView v;
    v.stage = UpdateStage::Checking;
    setUpdateView(v);
    updateThread_ = std::thread([this] {
        UpdateView result;
        UpdateResult r = fetchLatestRelease(result.release, &updateCancel_);
        if (r.error == UpdateError::Cancelled) {
            result.stage = UpdateStage::Idle;
        } else if (!r.ok()) {
            result.stage = UpdateStage::Failed;
            result.error = updateErrorText(r);
        } else {
            result.stage = compareVersions(result.release.version, MR_VERSION_STRING) > 0 ? UpdateStage::Available : UpdateStage::UpToDate;
        }
        setUpdateView(result);
        updateRunning_ = false;
    });
}

void App::installUpdate() {
    UpdateView start = updateView();
    if (start.stage != UpdateStage::Available && start.stage != UpdateStage::Failed) return;
    if (activeRepairs() > 0 || queuedRepairs() > 0) return;
    if (start.release.archiveUrl.empty() || updateRunning_.exchange(true)) return;
    joinUpdateThread();
    updateCancel_ = false;
    start.stage = UpdateStage::Downloading;
    start.progress = 0.f;
    start.error.clear();
    setUpdateView(start);
    updateThread_ = std::thread([this, start] {
        UpdateView v = start;
        fs::path archive;
        UpdateResult r = downloadRelease(start.release, archive, [&](double p) {
            v.progress = float(p);
            setUpdateView(v);
        }, &updateCancel_);
        if (r.ok()) {
            v.stage = UpdateStage::Installing;
            setUpdateView(v);
            r = installRelease(archive, start.release.version);
        }
        if (r.ok()) {
            v.stage = UpdateStage::Installed;
        } else if (r.error == UpdateError::Cancelled) {
            // Back to the offer: nothing was changed, and the release is still known.
            v.stage = UpdateStage::Available;
        } else {
            v.stage = UpdateStage::Failed;
            v.error = updateErrorText(r);
        }
        setUpdateView(v);
        updateRunning_ = false;
    });
}

void App::cancelUpdate() { updateCancel_ = true; }

bool App::restartIntoUpdate() {
    if (updateView().stage != UpdateStage::Installed) return false;
    joinUpdateThread();
    // The new version reads these right away, before this one has finished closing.
    saveSettings();
    if (launchInstalledOrRollback()) return true;
    UpdateView v = updateView();
    v.stage = UpdateStage::Failed;
    v.error = tr(S::UpdErrBlocked);
    setUpdateView(v);
    return false;
}

void App::saveSettings() {
    fs::path dir = settingsDir();
    {
        std::ofstream o(dir / L"settings.txt");
        o << "output=" << pathUtf8(settings_.outputDir) << "\n";
        o << "language=" << settings_.language << "\n";
        o << "parallel=" << settings_.parallel << "\n";
        o << "remember=" << (settings_.rememberSources ? 1 : 0) << "\n";
    }
    std::ofstream s(dir / L"sources.txt");
    if (settings_.rememberSources) {
        for (const auto& m : sources_) s << pathUtf8(m->path) << "\n";
    }
}

} // namespace app
