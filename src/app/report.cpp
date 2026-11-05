#include "report.h"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <fstream>
#include <sstream>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "../version.h"

namespace app {

namespace {

wchar_t gCrashFile[MAX_PATH * 4] = {};

// Runs in a broken process, so it only uses plain Windows calls and memory on the stack.
void writeCrashNote(const char* what, const EXCEPTION_POINTERS* info) {
    HANDLE f = CreateFileW(gCrashFile, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    const auto base = reinterpret_cast<ULONG64>(GetModuleHandleW(nullptr));
    char text[2048];
    int n = snprintf(text, sizeof text, "Max Video Repair %s crashed: %.512s\n", MR_VERSION_STRING, what);
    if (info && info->ExceptionRecord && info->ContextRecord) {
        const auto address = reinterpret_cast<ULONG64>(info->ExceptionRecord->ExceptionAddress);
        n += snprintf(text + n, sizeof text - size_t(n), "Exception 0x%08lX at +0x%llX\nStack:", info->ExceptionRecord->ExceptionCode, address - base);
        // Walks the stack through the exception tables of the program. The numbers are offsets inside MaxVideoRepair.exe.
        CONTEXT ctx = *info->ContextRecord;
        for (int i = 0; i < 24 && size_t(n) + 32 < sizeof text; ++i) {
            ULONG64 imageBase = 0;
            RUNTIME_FUNCTION* fn = RtlLookupFunctionEntry(ctx.Rip, &imageBase, nullptr);
            if (!fn) break;
            PVOID handlerData = nullptr;
            ULONG64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, ctx.Rip, fn, &ctx, &handlerData, &frame, nullptr);
            if (!ctx.Rip) break;
            if (imageBase == base) n += snprintf(text + n, sizeof text - size_t(n), " +0x%llX", ctx.Rip - base);
            else n += snprintf(text + n, sizeof text - size_t(n), " ?");
        }
        n += snprintf(text + n, sizeof text - size_t(n), "\n");
    }
    DWORD written = 0;
    WriteFile(f, text, DWORD(n), &written, nullptr);
    CloseHandle(f);
}

LONG WINAPI onException(EXCEPTION_POINTERS* info) {
    writeCrashNote("unhandled exception", info);
    return EXCEPTION_CONTINUE_SEARCH;
}

[[noreturn]] void onTerminate() {
    const char* what = "std::terminate";
    std::string detail;
    if (std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& ex) {
            detail = ex.what();
            what = detail.c_str();
        } catch (...) {
            what = "unknown C++ exception";
        }
    }
    writeCrashNote(what, nullptr);
    TerminateProcess(GetCurrentProcess(), 3);
    std::abort();
}

std::string windowsVersion() {
    using RtlGetVersionFn = LONG(WINAPI*)(RTL_OSVERSIONINFOW*);
    RTL_OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof v;
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        auto fn = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")));
        if (fn) fn(&v);
    }
    return std::to_string(v.dwMajorVersion) + "." + std::to_string(v.dwMinorVersion) + "." + std::to_string(v.dwBuildNumber);
}

void replaceAll(std::string& s, const std::string& what, const std::string& with) {
    if (what.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(what, pos)) != std::string::npos) {
        s.replace(pos, what.size(), with);
        pos += with.size();
    }
}

const char* statusName(RepairStatus s) {
    switch (s) {
        case RepairStatus::Pending: return "pending";
        case RepairStatus::Working: return "working";
        case RepairStatus::Done: return "done";
        case RepairStatus::DoneWithWarnings: return "done with warnings";
        case RepairStatus::Failed: return "failed";
        case RepairStatus::Cancelled: return "cancelled";
    }
    return "?";
}

void describeMovie(std::ostringstream& o, const char* title, const MovieInfo& m) {
    o << title << ": " << m.path.extension().string() << ", " << m.fileSize << " bytes";
    if (!m.otherContainer.empty()) o << ", container " << m.otherContainer;
    o << ", layout " << m.topLayout;
    if (!m.brand.empty()) o << ", brand " << m.brand;
    if (!m.writer.empty()) o << ", writer " << m.writer;
    o << "\n";
    for (const auto& t : m.tracks) {
        if (t.isVideo) o << "  video " << t.fourcc << " " << t.video.width << "x" << t.video.height << ", frames " << t.sampleCount << "\n";
        else o << "  audio " << t.fourcc << " " << t.audioRate << " Hz, " << t.audioChannels << " ch\n";
    }
}

// Replaces folder and file names with neutral ones. Sample names appear in the log, so all known names are covered.
void hideNames(std::string& text, const App& app, const BrokenItem* selected) {
    struct Name {
        std::string text, replacement;
    };
    std::vector<Name> names;
    auto add = [&](const fs::path& p, const std::string& label) {
        names.push_back({pathUtf8(p), "<" + label + ">"});
        names.push_back({pathUtf8(p.filename()), "<" + label + ">"});
        // A name like "1" would also match every number in the report, and it says nothing about the user anyway.
        if (pathUtf8(p.stem()).size() >= 4) names.push_back({pathUtf8(p.stem()), "<" + label + ">"});
        names.push_back({pathUtf8(p.parent_path()), "<folder>"});
    };
    if (selected) add(selected->path, "broken video");
    int n = 0;
    for (const auto& b : app.broken()) add(b->path, "video " + std::to_string(++n));
    n = 0;
    for (const auto& s : app.sources()) add(s->path, "sample " + std::to_string(++n));
    std::sort(names.begin(), names.end(), [](const Name& a, const Name& b) { return a.text.size() > b.text.size(); });
    for (const auto& name : names) replaceAll(text, name.text, name.replacement);

    wchar_t profile[MAX_PATH * 2] = {};
    if (GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH * 2) > 0) replaceAll(text, toUtf8(profile), "<home>");
    wchar_t user[256] = {};
    if (GetEnvironmentVariableW(L"USERNAME", user, 256) > 0 && wcslen(user) >= 3) replaceAll(text, toUtf8(user), "<user>");
}

std::string percentEncode(const std::string& s) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3 / 2);
    for (char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out += ch;
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

// Cuts encoded text at a whole-character boundary so that the browser form never receives a broken letter.
std::string encodeLimited(const std::string& text, size_t limit) {
    std::string out = percentEncode(text);
    if (out.size() <= limit) return out;
    size_t cut = limit;
    while (cut > 0) {
        // Back up to the start of an escape sequence if the cut landed inside one.
        size_t at = cut;
        if (at >= 1 && out[at - 1] == '%') at -= 1;
        else if (at >= 2 && out[at - 2] == '%') at -= 2;
        // A byte that continues a UTF-8 letter (%80..%BF) cannot start the next piece.
        const bool continuation = at + 2 < out.size() && out[at] == '%' && (out[at + 1] == '8' || out[at + 1] == '9' || out[at + 1] == 'A' || out[at + 1] == 'B');
        if (!continuation) {
            cut = at;
            break;
        }
        cut = at - 1;
    }
    return out.substr(0, cut);
}

} // namespace

void installCrashHandler(const fs::path& settingsFolder) {
    const std::wstring path = (settingsFolder / L"last-crash.txt").wstring();
    wcsncpy(gCrashFile, path.c_str(), MAX_PATH * 4 - 1);
    SetUnhandledExceptionFilter(onException);
    std::set_terminate(onTerminate);
}

std::string takeCrashNote(const fs::path& settingsFolder) {
    const fs::path file = settingsFolder / L"last-crash.txt";
    std::string text;
    {
        std::ifstream in(file, std::ios::binary);
        if (!in) return {};
        std::ostringstream all;
        all << in.rdbuf();
        text = all.str();
    }
    std::error_code ec;
    fs::remove(file, ec);
    return text;
}

std::string buildDiagnostics(const App& app, const BrokenItem* selected, const ReportInput& input) {
    std::ostringstream o;
    o << "Max Video Repair " << MR_VERSION_STRING << ", Windows " << windowsVersion() << ", language " << currentLanguage() << "\n";
    o << "ffmpeg: " << (app.ffmpegPath().empty() ? "not found" : "found") << "\n";
    o << "Videos: " << app.broken().size() << ", samples: " << app.sources().size() << "\n";
    if (!input.crashNote.empty()) o << "\n" << input.crashNote;
    if (selected) {
        o << "\n";
        describeMovie(o, "Selected video", *selected->info);
        o << "Problem: " << selected->info->problem << "\n";
        std::lock_guard<std::mutex> lk(selected->m);
        const RepairOutcome& r = selected->outcome;
        o << "Status: " << statusName(r.status);
        if (!r.message.empty()) o << ": " << r.message;
        o << "\n";
        if (r.chosen >= 0 && size_t(r.chosen) < r.candidates.size()) describeMovie(o, "Sample used", *r.candidates[size_t(r.chosen)].reference);
        if (!r.log.empty()) {
            o << "Log:\n";
            for (const auto& l : r.log) o << "  " << l << "\n";
        }
    }
    std::string text = o.str();
    if (input.hideNames) hideNames(text, app, selected);
    return text;
}

std::string buildReport(const App& app, const BrokenItem* selected, const ReportInput& input) {
    std::string out = input.description;
    if (input.includeDetails) {
        if (!out.empty()) out += "\n\n";
        out += buildDiagnostics(app, selected, input);
    }
    return out;
}

std::wstring issueUrl(const App& app, const BrokenItem* selected, const ReportInput& input) {
    // ShellExecute and some browsers cut addresses at about 2000 characters. The whole report is on the clipboard anyway.
    constexpr size_t kLimit = 1900;
    std::string url = MR_REPO_URL "/issues/new?template=bug_report.yml&version=" MR_VERSION_STRING;
    size_t left = kLimit > url.size() ? kLimit - url.size() : 0;
    std::string what = encodeLimited(input.description, input.includeDetails ? left / 2 : left);
    if (!what.empty()) {
        url += "&what=" + what;
        left -= std::min(left, what.size() + 6);
    }
    if (input.includeDetails && left > 16) url += "&details=" + encodeLimited(buildDiagnostics(app, selected, input), left - 9);
    return fromUtf8(url);
}

std::wstring mailUrl(const std::string& address, const std::string& report) {
    return fromUtf8("mailto:" + address + "?subject=" + percentEncode("Max Video Repair " MR_VERSION_STRING) + "&body=" + encodeLimited(report, 1700));
}

} // namespace app
