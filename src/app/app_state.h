// Application state and background work. The interface only reads it and gives commands.
#pragma once
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

#include "../core/repair.h"
#include "../core/update.h"

namespace app {

using namespace mr;

enum class Intent { Auto, Broken, Source };

// Step of the update window, as shown to the user.
enum class UpdateStage { Idle, Checking, UpToDate, Available, Downloading, Installing, Installed, Failed };

struct UpdateView {
    UpdateStage stage = UpdateStage::Idle;
    ReleaseInfo release;
    float progress = 0.f;
    std::string error;
};

// A broken video in the queue.
struct BrokenItem {
    u64 id = 0;
    fs::path path;
    std::shared_ptr<const MovieInfo> info;
    MoviePtr forcedReference;  // guarded by m: the interface sets it, a repair thread reads it

    // Preliminary matching: which sample fits best by description.
    u64 rankedForVersion = 0;
    std::vector<Candidate> ranking;

    std::atomic<bool> cancel{false};
    std::atomic<float> progress{0.f};
    std::atomic<bool> queued{false};

    mutable std::mutex m;      // guards outcome, stage and forcedReference
    RepairOutcome outcome;
    std::string stage;
    double startedAt = 0;
    double finishedAt = 0;

    RepairStatus status() const {
        std::lock_guard<std::mutex> lk(m);
        return outcome.status;
    }
};
using BrokenPtr = std::shared_ptr<BrokenItem>;

struct SourceGroup {
    u64 key = 0;
    std::string title;
    std::string subtitle;
    std::vector<MoviePtr> files;
    bool open = false;
};

struct Settings {
    fs::path outputDir;     // empty: the "Repaired" folder next to each file
    int parallel = 2;
    bool rememberSources = true;
    std::string language;   // empty: follow the Windows language
};

struct Thumbnail {
    int width = 0, height = 0;
    Bytes rgba;
    fs::path forPath;
};

// The folder of settings.txt and sources.txt.
fs::path settingsDir();

// Sets the language before any window exists: the saved choice, otherwise the Windows language.
void initLanguage();

class App {
public:
    App();
    ~App();

    // Interface commands
    void addPaths(const std::vector<fs::path>& paths, Intent intent);
    void pump();             // call on every frame from the interface thread
    void startAll();
    void startOne(const BrokenPtr& item);
    void cancelOne(const BrokenPtr& item);
    void cancelAll();
    void removeBroken(u64 id);
    void removeFinished();
    void clearBroken();
    void removeSource(const fs::path& p);
    void clearSources();
    void moveToBroken(const MoviePtr& source);
    void saveSettings();
    void requestThumbnail(const fs::path& path);
    bool takeThumbnail(Thumbnail& out);
    void setOutputDir(const fs::path& dir);
    void setLanguageChoice(const std::string& code);

    // Updates run in their own thread and report through updateView().
    void checkForUpdates();
    void installUpdate();
    void cancelUpdate();
    UpdateView updateView() const;
    // Restarts into the installed version. True: the program should now close.
    bool restartIntoUpdate();

    // Data for the interface (interface thread only)
    const std::vector<BrokenPtr>& broken() const { return broken_; }
    const std::vector<MoviePtr>& sources() const { return sources_; }
    std::vector<SourceGroup>& sourceGroups() { return groups_; }
    Settings& settings() { return settings_; }
    const fs::path& ffmpegPath() const { return ffmpeg_; }
    int indexingCount() const { return indexing_.load(); }
    std::string takeToast();
    int activeRepairs() const { return active_.load(); }
    int queuedRepairs() const;

    double now() const;

private:
    struct ProbeTask {
        fs::path path;
        Intent intent;
    };
    struct ProbeDone {
        std::shared_ptr<const MovieInfo> info;
        Intent intent;
    };

    void probeThread();
    void repairThread();
    void thumbThread();
    void runRepair(const BrokenPtr& item);
    void rebuildGroups();
    void loadSettings();
    void toast(const std::string& s);
    void acceptProbe(ProbeDone&& d);
    void setUpdateView(const UpdateView& v);
    void joinUpdateThread();

    Settings settings_;
    mutable std::mutex outputM_;  // repair threads read the output folder while settings may change it
    fs::path outputDir_;
    fs::path ffmpeg_;
    MatchHints hints_;

    std::vector<BrokenPtr> broken_;
    std::vector<MoviePtr> sources_;
    std::vector<SourceGroup> groups_;
    u64 sourcesVersion_ = 1;
    u64 nextId_ = 1;
    size_t rankCursor_ = 0;
    bool groupsDirty_ = false;
    int skippedOther_ = 0;

    // Reading files
    std::mutex probeM_;
    std::condition_variable probeCv_;
    std::deque<ProbeTask> probeQueue_;
    std::vector<ProbeDone> probeDone_;
    std::atomic<int> indexing_{0};

    // Repair
    std::mutex repairM_;
    std::condition_variable repairCv_;
    std::deque<BrokenPtr> repairQueue_;
    std::atomic<int> active_{0};
    std::atomic<int> parallelLimit_{2};

    // A snapshot of the samples for tasks: each task works with its own copy of the list.
    std::mutex poolM_;
    std::vector<MoviePtr> sourcePool_;

    // Preview
    std::mutex thumbM_;
    std::condition_variable thumbCv_;
    std::deque<fs::path> thumbQueue_;
    std::vector<Thumbnail> thumbDone_;

    std::mutex toastM_;
    std::string toast_;

    mutable std::mutex updateM_;
    UpdateView update_;
    std::thread updateThread_;
    std::atomic<bool> updateCancel_{false};
    std::atomic<bool> updateRunning_{false};

    std::atomic<bool> stop_{false};
    std::vector<std::thread> threads_;
};

} // namespace app
