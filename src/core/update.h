// Updates from GitHub Releases. Nothing here runs by itself: every step starts from a button or a command.
//
// What protects the user: only https to GitHub, a SHA-256 check against the SHA256SUMS.txt of the release, the version
// inside the new program must match the release, and a signed program accepts only a new version signed by the same signer.
#pragma once
#include <functional>

#include "common.h"

namespace mr {

enum class UpdateError { None, Network, NoReleases, BadResponse, NoAsset, Checksum, Signature, Folder, Unpack, Version, Cancelled };

struct UpdateResult {
    UpdateError error = UpdateError::None;
    std::string detail;
    bool ok() const { return error == UpdateError::None; }
};

// The translated text for the user.
std::string updateErrorText(const UpdateResult& r);

struct ReleaseInfo {
    std::string version;      // "1.2.3", without the leading v
    std::string pageUrl;      // the release page in a browser
    std::string notes;        // what changed, as written in the release
    std::string archiveUrl;
    std::string archiveName;
    std::string sumsUrl;
    u64 archiveSize = 0;
};

// Negative if a < b, zero if equal, positive if a > b. Compares number by number: 1.10.0 is newer than 1.9.9.
int compareVersions(const std::string& a, const std::string& b);

UpdateResult fetchLatestRelease(ReleaseInfo& out, const std::atomic<bool>* cancel);

// Downloads the archive into the temp folder and checks its checksum.
UpdateResult downloadRelease(const ReleaseInfo& release, fs::path& archive, const std::function<void(double)>& progress, const std::atomic<bool>* cancel);

// Replaces the program files with the ones from the archive. Running programs can be renamed on Windows, so the old files
// are moved aside and removed on the next start. On any error everything is put back.
UpdateResult installRelease(const fs::path& archive, const std::string& version);

// Starts the new MaxVideoRepair.exe. If Windows refuses, the previous version is put back and false is returned.
bool launchInstalledOrRollback();

// Removes the files left over from a previous update.
void removeUpdateLeftovers();

enum class SignatureState { Unsigned, Valid, Invalid };

// The Authenticode state of a file and, when it is valid, the name of its signer.
SignatureState checkSignature(const fs::path& file, std::string* signer);

} // namespace mr
