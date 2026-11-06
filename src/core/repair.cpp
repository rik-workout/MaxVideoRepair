#include "repair.h"

#include <cmath>
#include <thread>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace mr {

namespace {

constexpr u32 kTrialFrames = 150;       // frames in one trial
constexpr u64 kTrialWindow = 96 * 1024 * 1024;

u64 hashBytes(const Bytes& b, u64 seed) {
    u64 h = seed ^ 0xcbf29ce484222325ULL;
    for (u8 c : b) {
        h ^= c;
        h *= 0x100000001b3ULL;
    }
    return h;
}

std::string layoutBeforeMdat(const std::string& layout) {
    size_t p = layout.find("mdat");
    return p == std::string::npos ? layout : layout.substr(0, p);
}

// Reserves a name for the result by creating its empty ".part" file. Videos are repaired in parallel, and two files
// with the same name from different folders can go to the same output folder: without this, one would replace the other.
fs::path reserveOutput(const fs::path& dir, const std::wstring& stem, const std::wstring& ext) {
    std::error_code ec;
    for (int i = 1; i < 10000; ++i) {
        const std::wstring suffix = i == 1 ? L"_repaired" : L"_repaired (" + std::to_wstring(i) + L")";
        const fs::path candidate = dir / (stem + suffix + ext);
        if (fs::exists(candidate, ec)) continue;
        fs::path part = candidate;
        part += L".part";
        HANDLE h = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            return candidate;
        }
        // The name is taken. Any other reason, such as a read-only folder, will not change with the next name.
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS) break;
    }
    return dir / (stem + L"_repaired" + ext);
}

void removeReservation(const fs::path& output) {
    fs::path part = output;
    part += L".part";
    std::error_code ec;
    fs::remove(part, ec);
}

// Keeps only the frames from the first keyframe on, and the audio after it.
void trimToFirstKey(ScanResult& s) {
    size_t k = 0;
    while (k < s.video.size() && !s.video[k].key) ++k;
    if (k == 0 || k >= s.video.size()) return;
    const u64 cut = s.video[k].offset;
    s.video.erase(s.video.begin(), s.video.begin() + std::ptrdiff_t(k));
    size_t a = 0;
    while (a < s.audio.size() && s.audio[a].offset < cut) ++a;
    s.audio.erase(s.audio.begin(), s.audio.begin() + std::ptrdiff_t(a));
    for (auto& v : s.video) v.audioBefore = v.audioBefore > a ? v.audioBefore - u32(a) : 0;
}

// Damage inside a trial says something about the file, not about the sample: the decoder trips over it with any settings.
// So the trial uses the longest intact stretch. Frames after the damage are usable only from a keyframe on.
void keepCleanStretch(ScanResult& s) {
    if (s.gaps.empty() || s.video.size() < 2) return;
    size_t bestFrom = 0, bestCount = 0;
    size_t i = 0;
    while (i < s.video.size()) {
        size_t e = i + 1;
        while (e < s.video.size()) {
            const u64 prevEnd = s.video[e - 1].offset + s.video[e - 1].size;
            const u64 next = s.video[e].offset;
            bool broken = false;
            for (const auto& g : s.gaps) broken = broken || (g.first >= prevEnd && g.first < next);
            if (broken) break;
            ++e;
        }
        size_t k = i;
        if (i > 0) {
            while (k < e && !s.video[k].key) ++k;
        }
        if (e - k > bestCount) {
            bestFrom = k;
            bestCount = e - k;
        }
        i = e;
    }
    if (!bestCount || bestCount == s.video.size()) return;
    const u64 from = s.video[bestFrom].offset;
    const u64 to = s.video[bestFrom + bestCount - 1].offset + s.video[bestFrom + bestCount - 1].size;
    s.video.erase(s.video.begin() + std::ptrdiff_t(bestFrom + bestCount), s.video.end());
    s.video.erase(s.video.begin(), s.video.begin() + std::ptrdiff_t(bestFrom));
    size_t a = 0;
    // The start of the stretch may be the very start of the recording: then the audio before it is kept too.
    if (bestFrom > 0) {
        while (a < s.audio.size() && s.audio[a].offset < from) ++a;
    }
    size_t b = a;
    while (b < s.audio.size() && s.audio[b].offset < to) ++b;
    s.audio.resize(b);
    s.audio.erase(s.audio.begin(), s.audio.begin() + std::ptrdiff_t(a));
    for (auto& v : s.video) v.audioBefore = v.audioBefore > a ? v.audioBefore - u32(a) : 0;
    s.lastEnd = to;
}

struct WindowTrial {
    bool ran = false;
    double coverage = 0;
    u32 frames = 0;
    DecodeReport decode;
    u32 sliceBad = 0, sliceGood = 0;
    u32 numBad = 0, numGood = 0;
    u32 aac = 0;
};

// One trial run: some frames from a part of the file are built into a small video and decoded.
WindowTrial runWindow(FileView& f, const MovieInfo& broken, const MovieInfo& ref, const TrackInfo& rv, const TrackInfo* ra,
                      u64 start, u64 end, bool needKey, const RepairOptions& opt, const TaskControl& ctl, int windowId) {
    WindowTrial t;
    ScanParams sp;
    sp.video = &rv;
    sp.audio = ra;
    setSampleTraits(sp, ref);
    sp.start = start;
    sp.end = end;
    sp.maxFrames = needKey ? kTrialFrames * 8 : kTrialFrames;
    TaskControl quiet;
    quiet.cancel = ctl.cancel;
    ScanResult s = scanMedia(f, sp, &quiet);
    if (s.cancelled) return t;
    t.ran = true;
    // A trial from the middle of the file starts inside a frame, so coverage is counted from the first frame found.
    u64 firstFound = s.video.empty() ? start : s.video.front().offset;
    if (!s.audio.empty()) firstFound = std::min(firstFound, s.audio.front().offset);
    u64 span = s.lastEnd > firstFound ? s.lastEnd - firstFound : 1;
    t.coverage = s.coverage(span);
    t.sliceBad = s.badSlices;
    t.sliceGood = s.goodSlices;
    t.numBad = s.frameNumBreaks;
    t.numGood = s.frameNumOk;
    t.aac = s.aacFrames;
    if (needKey) trimToFirstKey(s);
    keepCleanStretch(s);
    if (s.video.size() > kTrialFrames) {
        // A limited number of frames, and the audio up to the end of the last one.
        s.video.resize(kTrialFrames);
        const u64 cut = s.video.back().offset + s.video.back().size;
        size_t a = 0;
        while (a < s.audio.size() && s.audio[a].offset < cut) ++a;
        s.audio.resize(a);
        s.lastEnd = cut;
    }
    t.frames = u32(s.video.size());
    if (s.video.empty() || opt.ffmpeg.empty()) return t;

    u64 from = s.video.front().offset;
    if (!s.audio.empty()) from = std::min(from, s.audio.front().offset);
    fs::path tmp = tempDirectory() / (L"trial_" + std::to_wstring(std::hash<std::thread::id>{}(std::this_thread::get_id())) + L"_" + std::to_wstring(windowId) + L".mp4");
    BuildParams bp;
    bp.reference = &ref;
    bp.refVideo = &rv;
    bp.refAudio = ra;
    bp.scan = &s;
    bp.source = broken.path;
    bp.output = tmp;
    bp.copyFrom = from;
    bp.copyTo = s.lastEnd;
    BuildResult br = buildMovie(bp, &quiet);
    if (br.ok) t.decode = decodeCheck(opt.ffmpeg, tmp, -1, 0, ctl.cancel ? &quiet : nullptr);
    std::error_code ec;
    fs::remove(tmp, ec);
    return t;
}

// A VP9 frame has no length, its end is the start of the next frame. Audio between frames can be separated
// only if the audio itself has reliable boundaries. Otherwise it just stays at the end of a frame, and the decoder ignores it.
const TrackInfo* usableAudio(const TrackInfo* rv, const TrackInfo* ra) {
    if (!ra || !rv || rv->video.codec != VideoCodec::Vp9) return ra;
    switch (ra->audioKind) {
        case AudioKind::Aac: case AudioKind::Ac3: case AudioKind::Eac3: case AudioKind::Alac: case AudioKind::Flac:
            return ra;
        default:
            return nullptr;
    }
}

// The real test of a sample on this file.
void trialCandidate(FileView& f, const MovieInfo& broken, Candidate& c, const RepairOptions& opt, const TaskControl& ctl) {
    const MovieInfo& ref = *c.reference;
    const TrackInfo* rv = ref.videoTrack();
    const TrackInfo* ra = usableAudio(rv, ref.audioTrack());
    if (!rv || rv->video.codec == VideoCodec::None) {
        c.trial = TrialState::Failed;
        c.trialNote = tr(S::TrialNoVideoSettings);
        return;
    }
    u64 end = broken.mediaEnd ? broken.mediaEnd : broken.fileSize;
    u64 headEnd = std::min(end, broken.mediaStart + kTrialWindow);
    WindowTrial head = runWindow(f, broken, ref, *rv, ra, broken.mediaStart, headEnd, false, opt, ctl, 1);
    if (!head.ran) {
        c.trialNote = tr(S::Cancelled);
        return;
    }

    WindowTrial mid;
    if (end > broken.mediaStart + kTrialWindow * 3) {
        u64 midStart = broken.mediaStart + (end - broken.mediaStart) / 2;
        mid = runWindow(f, broken, ref, *rv, ra, midStart, std::min(end, midStart + kTrialWindow), true, opt, ctl, 2);
    }

    u32 frames = head.decode.frames + mid.decode.frames;
    u32 errors = head.decode.videoErrors + mid.decode.videoErrors;
    c.decodeRan = head.decode.ran;
    c.decodedFrames = frames;
    c.decodeErrors = errors;
    double cov = head.coverage;
    if (mid.ran && mid.frames > 0) cov = std::min(cov, mid.coverage);
    c.coverage = cov;

    u32 sliceTotal = head.sliceBad + head.sliceGood;
    double sliceOk = sliceTotal ? double(head.sliceGood) / sliceTotal : 0;
    u32 numTotal = head.numBad + head.numGood;
    double numOk = numTotal ? double(head.numGood) / numTotal : 1;

    const u32 expected = head.frames + (mid.ran ? mid.frames : 0);
    double parseQuality = cov * 0.5 + sliceOk * 0.3 + numOk * 0.2;
    double decodeQuality = 0;
    if (c.decodeRan && frames > 0 && expected > 0) {
        double errRate = double(errors) / std::max<u32>(frames, 1);
        double frameShare = std::min(1.0, double(frames) / expected);
        decodeQuality = std::max(0.0, 1.0 - errRate * 2.0) * frameShare;
    }
    bool parsedOk = cov >= 0.9 && sliceOk >= 0.98 && numOk >= 0.9 && head.frames > 0;
    bool decodeOk = false;
    if (c.decodeRan) {
        decodeOk = frames > 0 && frames + 3 >= expected && double(errors) <= std::max(1.0, frames * 0.01);
        c.finalScore = int(std::round(decodeQuality * 70 + parseQuality * 20 + c.metaScore * 0.10));
    } else {
        decodeOk = parsedOk;  // no ffmpeg: only the structure can be checked
        c.finalScore = int(std::round(parseQuality * 80 + c.metaScore * 0.20));
    }
    c.trial = parsedOk && decodeOk ? TrialState::Passed : TrialState::Failed;

    if (c.trial == TrialState::Passed) {
        c.trialNote = c.decodeRan ? trf(S::TrialPassedDecoded, frames) : std::string(tr(S::TrialPassedStructure));
    } else if (cov < 0.9) {
        c.trialNote = trf(S::TrialLowCoverage, cov * 100);
    } else if (c.decodeRan && frames == 0) {
        c.trialNote = tr(S::TrialNoDecode);
    } else {
        c.trialNote = trf(S::TrialDecodeErrors, errors, frames);
    }
    const std::string& firstErr = !head.decode.firstError.empty() ? head.decode.firstError : mid.decode.firstError;
    if (c.trial != TrialState::Passed && !firstErr.empty()) c.detail = firstErr;
}

void logLine(RepairOutcome& o, std::string line) { o.log.push_back(std::move(line)); }

// Remuxing of containers whose data describes itself.
void repairOtherContainer(const MovieInfo& broken, const RepairOptions& opt, const fs::path& dir, const TaskControl& ctl, RepairOutcome& o) {
    // MP4 fits most often, but not everything goes into it: uncompressed audio from AVI or old codecs from FLV do not.
    // Then the result is MKV, which accepts any stream. Nothing is re-encoded either way.
    struct Target {
        const wchar_t* ext;
        const char* format;
    };
    static const Target kTargets[] = {{L".mp4", "mp4"}, {L".mkv", "matroska"}};
    std::string err;
    std::error_code ec;
    fs::path out;
    bool done = false;
    for (const Target& t : kTargets) {
        out = reserveOutput(dir, broken.path.stem().wstring(), t.ext);
        fs::path part = out;
        part += L".part";
        ctl.report(0.1, tr(S::StageRemux));
        std::string attempt;
        const bool ok = remuxCopy(opt.ffmpeg, broken.path, part, t.format, &ctl, attempt);
        if (ok) {
            // As in a normal repair: the file gets its final name only when it is completely written.
            fs::rename(part, out, ec);
            if (!ec) {
                done = true;
                break;
            }
            attempt = trf(S::ErrRename, ec.message().c_str());
        }
        fs::remove(part, ec);
        if (err.empty()) err = attempt;
        if (ctl.cancelled()) break;
    }
    // Camcorders (AVCHD with LPCM) write Blu-ray PCM, which neither MP4 nor MKV accepts. Its samples are written as plain PCM
    // of the same depth: only the byte order changes, nothing is lost.
    if (!done && !ctl.cancelled()) {
        if (const char* pcm = plainPcmFor(opt.ffmpeg, broken.path, &ctl)) {
            out = reserveOutput(dir, broken.path.stem().wstring(), L".mkv");
            fs::path part = out;
            part += L".part";
            std::string attempt;
            if (remuxCopy(opt.ffmpeg, broken.path, part, "matroska", &ctl, attempt, pcm)) {
                fs::rename(part, out, ec);
                done = !ec;
                if (done) logLine(o, std::string("Blu-ray PCM audio written as ") + pcm);
            }
            if (!done) fs::remove(part, ec);
        }
    }
    if (!done) {
        o.status = ctl.cancelled() ? RepairStatus::Cancelled : RepairStatus::Failed;
        o.message = ctl.cancelled() ? std::string(tr(S::Cancelled)) : err;
        return;
    }

    ctl.report(0.9, tr(S::StageVerifying));
    DecodeReport rep = decodeCheck(opt.ffmpeg, out, -1, 0, &ctl);
    if (ctl.cancelled()) {
        fs::remove(out, ec);
        o.status = RepairStatus::Cancelled;
        o.message = tr(S::Cancelled);
        return;
    }
    if (rep.ran && rep.frames == 0) {
        fs::remove(out, ec);
        o.status = RepairStatus::Failed;
        o.message = tr(S::MsgNoFramesInOther);
        if (!rep.firstError.empty()) logLine(o, rep.firstError);
        return;
    }
    if (rep.ran) {
        logLine(o, "Check: " + std::to_string(rep.frames) + " frames, video errors " + std::to_string(rep.videoErrors) + ", audio errors " + std::to_string(rep.audioErrors));
        if (!rep.firstError.empty()) logLine(o, "    " + rep.firstError);
    }
    o.output = out;
    o.outputSize = fs::file_size(out, ec);
    o.timing.frames = rep.frames;
    if (rep.ran && (rep.videoErrors > 0 || rep.audioErrors > 0)) {
        o.status = RepairStatus::DoneWithWarnings;
        o.message = tr(S::MsgRemuxDamaged);
    } else {
        o.status = RepairStatus::Done;
        o.message = tr(S::MsgRemuxOk);
    }
}

} // namespace

u64 settingsKey(const MovieInfo& m) {
    // Only what affects reading the stream. The whole stsd cannot be used: it contains the average bitrate,
    // which differs in every file, so files with identical settings would land in different groups.
    u64 h = 7;
    if (const TrackInfo* v = m.videoTrack()) {
        h = hashBytes(Bytes{u8(v->video.codec), u8(v->video.nalLengthSize)}, h);
        for (const auto& s : v->video.vps) h = hashBytes(s, h);
        for (const auto& s : v->video.sps) h = hashBytes(s, h);
        for (const auto& s : v->video.pps) h = hashBytes(s, h);
        if (!isNalCodec(v->video.codec)) {
            // These codecs have no parameter sets. What matters is the format, the frame size and the fixed frame length of DNx.
            h = hashBytes(Bytes(v->fourcc.begin(), v->fourcc.end()), h);
            h = hashBytes(Bytes{u8(v->video.width >> 8), u8(v->video.width), u8(v->video.height >> 8), u8(v->video.height),
                                u8(v->video.fixedFrameSize >> 24), u8(v->video.fixedFrameSize >> 16), u8(v->video.fixedFrameSize >> 8),
                                u8(v->video.fixedFrameSize)}, h);
        } else if (v->video.sps.empty()) {
            h = hashBytes(v->stsd, h);
        }
    }
    if (const TrackInfo* a = m.audioTrack()) {
        h = hashBytes(Bytes{u8(a->audioKind), u8(a->aac.objectType), u8(a->aac.srIndex), u8(a->audioChannels), u8(a->audioRate >> 8), u8(a->audioRate)}, h);
    }
    return h;
}

void MatchHints::remember(const std::string& pattern, u64 key) {
    std::lock_guard<std::mutex> lk(m_);
    auto& v = known_[pattern];
    if (std::find(v.begin(), v.end(), key) == v.end()) v.push_back(key);
}

bool MatchHints::isKnown(const std::string& pattern, u64 key) const {
    std::lock_guard<std::mutex> lk(m_);
    auto it = known_.find(pattern);
    return it != known_.end() && std::find(it->second.begin(), it->second.end(), key) != it->second.end();
}

Candidate scoreCandidate(const MovieInfo& b, const MoviePtr& refPtr, const MatchHints* hints) {
    const MovieInfo& r = *refPtr;
    Candidate c;
    c.reference = refPtr;
    c.groupKey = settingsKey(r);
    int score = 25;

    const std::string& pb = b.pattern;
    if (pb == r.pattern) {
        score += 15;
        c.reasons.push_back(tr(S::ReasonSameName));
    }
    if (b.nameDay >= 0 && r.nameDay >= 0) {
        double days = std::fabs(double(b.nameDay - r.nameDay));
        int bonus = int(std::round(10.0 * std::exp(-days / 90.0)));
        score += bonus;
        if (days <= 45) c.reasons.push_back(tr(S::ReasonCloseDates));
    }
    if (b.path.parent_path() == r.path.parent_path()) {
        score += 3;
    }
    if (!b.ftyp.empty() && b.ftyp == r.ftyp) {
        score += 8;
        c.reasons.push_back(tr(S::ReasonSameFormat));
    } else if (!b.brand.empty() && b.brand != r.brand) {
        score -= 6;
    }
    if (layoutBeforeMdat(b.topLayout) == layoutBeforeMdat(r.topLayout)) {
        score += 7;
        c.reasons.push_back(tr(S::ReasonSameLayout));
    }

    const InbandInfo& ib = b.inband;
    const InbandInfo& ir = r.inband;
    if (!ib.x264Version.empty() && ib.x264Version == ir.x264Version) {
        score += 15;
        if (!ib.x264Options.empty() && ib.x264Options == ir.x264Options) {
            score += 15;
            c.reasons.push_back(tr(S::ReasonX264Same));
        } else {
            c.reasons.push_back(tr(S::ReasonX264Version));
        }
    } else if (!ib.x264Version.empty() || !ir.x264Version.empty()) {
        score -= 14;
    }
    if (!ib.lavc.empty() && ib.lavc == ir.lavc) {
        score += 8;
    } else if (!ib.lavc.empty() || !ir.lavc.empty()) {
        score -= 5;
    }
    if (ib.slicesPerFrame > 0 && ir.slicesPerFrame > 0) {
        if (ib.slicesPerFrame == ir.slicesPerFrame) {
            score += 6;
        } else {
            score -= 6;
        }
    }
    if (ib.usesAud == ir.usesAud) score += 4;
    else score -= 8;
    if (ib.startsWithAudio == ir.startsWithAudio) score += 2;

    // Edited files are re-encoded: their settings come from the editor, so they make bad samples.
    std::string lowWriter = r.writer;
    for (char& ch : lowWriter) ch = char(tolower(u8(ch)));
    if (lowWriter.find("clipchamp") != std::string::npos) {
        score -= 18;
        c.reasons.push_back(tr(S::ReasonEdited));
    }
    if (hints && hints->isKnown(pb, c.groupKey)) {
        score += 12;
        c.reasons.push_back(tr(S::ReasonBatchHint));
    }
    const TrackInfo* rv = r.videoTrack();
    if (rv && r.movieTimescale == 0) score -= 1;
    if (!rv || rv->video.codec == VideoCodec::None) score = 0;

    c.metaScore = std::clamp(score, 0, 100);
    return c;
}

std::vector<Candidate> rankCandidates(const MovieInfo& broken, const std::vector<MoviePtr>& refs, const MatchHints* hints) {
    std::vector<Candidate> out;
    out.reserve(refs.size());
    for (const auto& r : refs) {
        if (!r || !r->healthy) continue;
        if (r->path == broken.path) continue;
        out.push_back(scoreCandidate(broken, r, hints));
    }
    std::stable_sort(out.begin(), out.end(), [](const Candidate& a, const Candidate& b) { return a.metaScore > b.metaScore; });
    return out;
}

void repairFile(const MovieInfo& broken, const std::vector<MoviePtr>& refs, const RepairOptions& opt, MatchHints* hints,
                const TaskControl& ctl, RepairOutcome& o) {
    // The computer must not fall asleep during a repair: a big file would otherwise hang for hours.
    // This applies to this thread only and ends by itself when the repair is finished.
    struct KeepAwake {
        KeepAwake() { SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED); }
        ~KeepAwake() { SetThreadExecutionState(ES_CONTINUOUS); }
    } keepAwake;

    // Nothing to repair in an empty or almost empty file, and no sample would change that.
    if (broken.readable && broken.fileSize < 12) {
        o.status = RepairStatus::Failed;
        o.message = broken.problem;
        return;
    }

    o.status = RepairStatus::Working;
    std::error_code ec;
    fs::path dir = opt.outputDir.empty() ? broken.path.parent_path() / fromUtf8(tr(S::OutputFolderName)) : opt.outputDir;
    fs::create_directories(dir, ec);
    if (ec) {
        o.status = RepairStatus::Failed;
        o.message = trf(S::ErrCreateDir, pathUtf8(dir).c_str());
        return;
    }

    if (!broken.otherContainer.empty()) {
        repairOtherContainer(broken, opt, dir, ctl, o);
        return;
    }

    ctl.report(0.0, tr(S::StageChoosing));
    std::vector<MoviePtr> pool = refs;
    if (opt.forcedReference) pool = {opt.forcedReference};
    o.candidates = rankCandidates(broken, pool, hints);
    logLine(o, "Candidates: " + std::to_string(o.candidates.size()));
    if (o.candidates.empty()) {
        o.status = RepairStatus::Failed;
        o.message = tr(S::MsgNoSamples);
        return;
    }

    FileView f;
    if (!f.open(broken.path)) {
        o.status = RepairStatus::Failed;
        o.message = tr(S::ProbeCannotOpen);
        return;
    }

    // Trial order: one representative of each group of identical settings.
    std::vector<int> order;
    std::vector<u64> seen;
    for (int i = 0; i < int(o.candidates.size()); ++i) {
        u64 k = o.candidates[size_t(i)].groupKey;
        if (std::find(seen.begin(), seen.end(), k) == seen.end()) {
            seen.push_back(k);
            order.push_back(i);
        }
    }
    const int groupCount = int(order.size());
    int tried = 0;
    int groupLimit = std::max(1, opt.maxGroups);

    // A result built with a sample that passed the trial, but with decoder errors in the final check.
    // It removes itself if nothing replaces or accepts it.
    struct SpareFile {
        fs::path path;
        ~SpareFile() {
            std::error_code e;
            if (!path.empty()) fs::remove(path, e);
        }
    } spare;
    int sparePick = -1;
    BuildResult spareBuild;
    double spareCov = 0;
    u64 spareLost = 0;

    // Records the result in the report: the one place for everything below that counts as a finished file.
    auto finish = [&](int pick, const fs::path& out, const BuildResult& br, double cov, u64 lost, const std::string& warn) {
        const Candidate& c = o.candidates[size_t(pick)];
        if (hints) hints->remember(broken.pattern, c.groupKey);
        o.chosen = pick;
        o.output = out;
        o.outputSize = br.outputSize;
        o.timing = br.timing;
        o.coverage = cov;
        o.lostBytes = lost;
        o.status = warn.empty() ? RepairStatus::Done : RepairStatus::DoneWithWarnings;
        o.message = warn.empty() ? std::string(tr(S::Done)) : warn;
        ctl.report(1.0, tr(S::Done));
    };

    while (true) {
        // The next candidate
        int pick = -1;
        for (int idx : order) {
            if (o.candidates[size_t(idx)].trial == TrialState::NotTried && o.candidates[size_t(idx)].trialNote.empty()) {
                pick = idx;
                break;
            }
        }
        if (pick < 0 || tried >= groupLimit) break;
        Candidate& c = o.candidates[size_t(pick)];
        ++tried;
        ctl.report(0.02 + 0.08 * double(tried) / std::max(1, std::min(groupCount, groupLimit)), trf(S::StageTrying, tried, std::min(groupCount, groupLimit)));
        trialCandidate(f, broken, c, opt, ctl);
        logLine(o, pathUtf8(c.reference->path.filename()) + ": " + c.trialNote);
        if (!c.detail.empty()) logLine(o, "    " + c.detail);
        if (ctl.cancelled()) {
            o.status = RepairStatus::Cancelled;
            o.message = tr(S::Cancelled);
            return;
        }
        if (c.trial != TrialState::Passed) continue;

        // The sample passed the trial: repair the whole file.
        const MovieInfo& ref = *c.reference;
        const TrackInfo* rv = ref.videoTrack();
        const TrackInfo* ra = usableAudio(rv, ref.audioTrack());
        ScanParams sp;
        sp.video = rv;
        sp.audio = ra;
        setSampleTraits(sp, ref);
        sp.start = broken.mediaStart;
        sp.end = broken.mediaEnd ? broken.mediaEnd : broken.fileSize;
        TaskControl scanCtl;
        scanCtl.cancel = ctl.cancel;
        scanCtl.onProgress = [&](double p, const std::string& s) { ctl.report(0.1 + p * 0.45, s); };
        ScanResult scan = scanMedia(f, sp, &scanCtl);
        if (scan.cancelled) {
            o.status = RepairStatus::Cancelled;
            o.message = tr(S::Cancelled);
            return;
        }
        u64 span = scan.lastEnd > broken.mediaStart ? scan.lastEnd - broken.mediaStart : 1;
        double cov = scan.coverage(span);
        logLine(o, "Video frames: " + std::to_string(scan.video.size()) + ", audio frames: " + std::to_string(scan.audio.size()) +
                       ", recognized " + std::to_string(int(cov * 100)) + "%");
        if (cov < 0.5 || scan.video.empty()) {
            c.trial = TrialState::Failed;
            c.trialNote = trf(S::TrialWholeLowCoverage, int(cov * 100));
            continue;
        }

        std::wstring ext = ref.path.extension().wstring();
        if (ext.empty()) ext = L".mp4";
        fs::path out = reserveOutput(dir, broken.path.stem().wstring(), ext);
        BuildParams bp;
        bp.reference = &ref;
        bp.refVideo = rv;
        bp.refAudio = ra;
        bp.scan = &scan;
        bp.source = broken.path;
        bp.output = out;
        TaskControl buildCtl;
        buildCtl.cancel = ctl.cancel;
        buildCtl.onProgress = [&](double p, const std::string& s) { ctl.report(0.55 + p * 0.35, s); };
        BuildResult br = buildMovie(bp, &buildCtl);
        removeReservation(out);
        if (!br.ok) {
            if (ctl.cancelled()) {
                o.status = RepairStatus::Cancelled;
                o.message = tr(S::Cancelled);
                return;
            }
            o.status = RepairStatus::Failed;
            o.message = br.error;
            return;
        }

        // The final check of the finished file: its start and its very end.
        ctl.report(0.92, tr(S::StageVerifying));
        bool verified = true;
        bool decodedSomething = false;
        std::string warn;
        if (!opt.ffmpeg.empty()) {
            DecodeReport headRep = decodeCheck(opt.ffmpeg, out, -1, 300, &ctl);
            double tailAt = std::max(0.0, br.timing.seconds - 8.0);
            DecodeReport tailRep = decodeCheck(opt.ffmpeg, out, tailAt, 300, &ctl);
            if (ctl.cancelled()) {
                fs::remove(out, ec);
                o.status = RepairStatus::Cancelled;
                o.message = tr(S::Cancelled);
                return;
            }
            if (!headRep.ran) {
                // ffmpeg exists but did not start (Windows may have blocked it). The result is not bad, there is just nothing to check it with.
                warn = tr(headRep.blocked ? S::WarnFfmpegBlocked : S::WarnFfmpegNotRun);
                logLine(o, warn);
            } else {
                logLine(o, "Check of the start: " + std::to_string(headRep.frames) + " frames, errors " + std::to_string(headRep.videoErrors) +
                               "; of the end: " + std::to_string(tailRep.frames) + " frames, errors " + std::to_string(tailRep.videoErrors));
                if (!headRep.firstError.empty()) logLine(o, "    start: " + headRep.firstError);
                if (!tailRep.firstError.empty()) logLine(o, "    end: " + tailRep.firstError);
                decodedSomething = headRep.frames > 0;
                if (headRep.frames == 0 || double(headRep.videoErrors) > std::max(2.0, headRep.frames * 0.02)) verified = false;
                if (tailRep.frames == 0) warn = tr(S::WarnTailUnchecked);
                else if (double(tailRep.videoErrors) > std::max(2.0, tailRep.frames * 0.05)) warn = tr(S::WarnTailErrors);
            }
        } else {
            warn = tr(S::WarnFfmpegMissing);
        }
        if (!verified) {
            c.trial = TrialState::Failed;
            c.trialNote = tr(S::TrialFinalCheckFailed);
            // The trial with this sample passed without errors, so most likely the file is damaged rather than the settings wrong.
            // Another sample may turn out better, so it is tried too, but this result is kept: throwing away
            // an almost complete recording because of one bad spot is worse than handing it over with a warning.
            if (decodedSomething && spare.path.empty()) {
                spare.path = out;
                sparePick = pick;
                spareBuild = br;
                spareCov = cov;
                spareLost = scan.skippedBytes;
                logLine(o, "The file has decoding errors. The result is kept in reserve, trying the next sample");
            } else {
                fs::remove(out, ec);
                logLine(o, "The result is discarded, trying the next sample");
            }
            continue;
        }

        if (!spare.path.empty()) {
            fs::remove(spare.path, ec);
            spare.path.clear();
        }
        if (f.readErrors > 0) warn = tr(S::WarnReadErrors);
        if (scan.resyncs > 0 && warn.empty()) warn = trf(S::WarnDamagedRegions, int(scan.resyncs), humanSize(scan.skippedBytes).c_str());
        // A jump in the H.264 frame number means frames are gone: the damage may have fallen entirely into an audio gap.
        if ((scan.damagedAudioGaps > 0 || scan.frameNumBreaks > 0) && warn.empty()) warn = tr(S::WarnDamagedNearby);
        if (!ref.audioTrack() && warn.empty()) warn = tr(S::WarnRefNoAudio);
        if (ref.audioTrack() && !ra) {
            const std::string noAudio = tr(S::WarnVp9Audio);
            warn = warn.empty() ? noAudio : noAudio + ". " + warn;
        }
        // The lost sound must not be hidden behind a warning about damage.
        if (ra && ra->audioKind == AudioKind::Opaque) {
            const std::string opaque = tr(S::WarnAudioOpaque);
            warn = warn.empty() ? opaque : opaque + ". " + warn;
        }
        // Variable-size Opus packets have no boundaries, so they are matched by size.
        if (ra && ra->audioKind == AudioKind::Opus && !ra->fixedSampleSize && warn.empty()) warn = tr(S::WarnOpusApprox);
        finish(pick, out, br, cov, scan.skippedBytes, warn);
        return;
    }

    if (!spare.path.empty()) {
        // No better sample was found. Hand over what there is and be honest about the damage.
        Candidate& c = o.candidates[size_t(sparePick)];
        c.trial = TrialState::Passed;
        c.trialNote = tr(S::TrialPassedDamaged);
        const fs::path out = spare.path;
        spare.path.clear();
        finish(sparePick, out, spareBuild, spareCov, spareLost, tr(S::WarnDamagedSpare));
        return;
    }

    o.status = RepairStatus::Failed;
    o.message = tr(S::MsgNoSampleFits);
}

} // namespace mr
