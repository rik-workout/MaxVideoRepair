// Choosing a sample and repairing one file.
#pragma once
#include <map>
#include <memory>
#include <mutex>

#include "mp4.h"
#include "mux.h"
#include "scan.h"
#include "tools.h"

namespace mr {

using MoviePtr = std::shared_ptr<const MovieInfo>;

// How a sample did in the trials
enum class TrialState { NotTried, Passed, Failed };

struct Candidate {
    MoviePtr reference;
    int metaScore = 0;                // similarity by description (0-100)
    std::vector<std::string> reasons; // why it fits or does not fit: shown to the user
    u64 groupKey = 0;                 // samples with the same settings are checked once

    TrialState trial = TrialState::NotTried;
    double coverage = 0;              // the share of data recognized as frames
    u32 decodedFrames = 0;
    u32 decodeErrors = 0;
    bool decodeRan = false;
    int finalScore = 0;
    std::string trialNote;
    std::string detail;               // the first decoder error, for the log
};

enum class RepairStatus { Pending, Working, Done, DoneWithWarnings, Failed, Cancelled };

struct RepairOutcome {
    RepairStatus status = RepairStatus::Pending;
    std::string message;
    fs::path output;
    std::vector<Candidate> candidates;
    int chosen = -1;                  // index in candidates
    TimingReport timing;
    u64 outputSize = 0;
    double coverage = 0;
    u64 lostBytes = 0;
    std::vector<std::string> log;
};

struct RepairOptions {
    fs::path outputDir;               // empty: the "Repaired" subfolder next to the file
    fs::path ffmpeg;
    int maxGroups = 16;               // how many different settings to try per file
    MoviePtr forcedReference;         // the user chose the sample
};

// A hint shared between tasks: which settings fit files of this kind.
// It only speeds up the search: each file is still checked from scratch, and tasks do not depend on each other.
class MatchHints {
public:
    void remember(const std::string& pattern, u64 groupKey);
    bool isKnown(const std::string& pattern, u64 groupKey) const;

private:
    mutable std::mutex m_;
    std::map<std::string, std::vector<u64>> known_;
};

// Preliminary score by the file's description: name, date, recording program, encoder settings.
Candidate scoreCandidate(const MovieInfo& broken, const MoviePtr& reference, const MatchHints* hints);

// A sorted list of candidates.
std::vector<Candidate> rankCandidates(const MovieInfo& broken, const std::vector<MoviePtr>& references, const MatchHints* hints);

// A full repair of one file. Only this thread updates outcome while it works.
void repairFile(const MovieInfo& broken, const std::vector<MoviePtr>& references, const RepairOptions& opt,
                MatchHints* hints, const TaskControl& ctl, RepairOutcome& outcome);

// Group key: files with the same track settings are interchangeable as samples.
u64 settingsKey(const MovieInfo& m);

} // namespace mr
