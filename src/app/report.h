// Problem reports and crash notes. Nothing is sent by the program: the report goes to a browser form, the clipboard or a file.
#pragma once
#include <string>
#include <vector>

#include "app_state.h"

namespace app {

// Writes a short note to the settings folder if the program crashes. Installed once at startup.
void installCrashHandler(const fs::path& settingsFolder);

// The note from the previous run, if it crashed. The note is removed: it is offered only once.
std::string takeCrashNote(const fs::path& settingsFolder);

struct ReportInput {
    std::string description;
    std::string crashNote;
    bool includeDetails = true;
    bool hideNames = true;
};

// The technical part of a report: program and Windows versions, what is being repaired and the log of the selected video.
std::string buildDiagnostics(const App& app, const BrokenItem* selected, const ReportInput& input);

// The complete report as text.
std::string buildReport(const App& app, const BrokenItem* selected, const ReportInput& input);

// The address of the GitHub form, filled in as far as a browser address allows.
std::wstring issueUrl(const App& app, const BrokenItem* selected, const ReportInput& input);

// mailto: address for the optional email button.
std::wstring mailUrl(const std::string& address, const std::string& report);

} // namespace app
