#include "i18n.h"

#include <array>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cwctype>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "common.h"

namespace mr {

namespace {

constexpr size_t kCount = size_t(S::Count);
using Table = std::array<const char*, kCount>;

struct Entry {
    S id;
    const char* text;
};

#define X(id, text) {S::id, text},
const Entry kEn[] = {
#include "../i18n/en.inc"
};
const Entry kRu[] = {
#include "../i18n/ru.inc"
};
const Entry kDe[] = {
#include "../i18n/de.inc"
};
const Entry kFr[] = {
#include "../i18n/fr.inc"
};
const Entry kEs[] = {
#include "../i18n/es.inc"
};
const Entry kPt[] = {
#include "../i18n/pt.inc"
};
const Entry kNl[] = {
#include "../i18n/nl.inc"
};
const Entry kIt[] = {
#include "../i18n/it.inc"
};
const Entry kPl[] = {
#include "../i18n/pl.inc"
};
const Entry kUk[] = {
#include "../i18n/uk.inc"
};
const Entry kZh[] = {
#include "../i18n/zh.inc"
};
const Entry kJa[] = {
#include "../i18n/ja.inc"
};
#undef X

struct Pack {
    Language language;
    const Entry* entries;
    size_t count;
};

template <size_t N>
constexpr Pack pack(const char* code, const char* name, const Entry (&entries)[N]) {
    return Pack{Language{code, name}, entries, N};
}

const Pack kPacks[] = {
    pack("en", "English", kEn),
    pack("ru", "Русский", kRu),
    pack("de", "Deutsch", kDe),
    pack("fr", "Français", kFr),
    pack("es", "Español", kEs),
    pack("pt", "Português", kPt),
    pack("nl", "Nederlands", kNl),
    pack("it", "Italiano", kIt),
    pack("pl", "Polski", kPl),
    pack("uk", "Українська", kUk),
    pack("zh", "简体中文", kZh),
    pack("ja", "日本語", kJa),
};
constexpr size_t kPackCount = sizeof(kPacks) / sizeof(kPacks[0]);

// Built once and never changed afterwards, so any thread can read them without locks.
const std::array<Table, kPackCount>& tables() {
    static const std::array<Table, kPackCount> all = [] {
        std::array<Table, kPackCount> t{};
        for (size_t p = 0; p < kPackCount; ++p) {
            for (const Entry& e : kEn) t[p][size_t(e.id)] = e.text;
            for (size_t i = 0; i < kPacks[p].count; ++i) t[p][size_t(kPacks[p].entries[i].id)] = kPacks[p].entries[i].text;
        }
        return t;
    }();
    return all;
}

std::atomic<size_t> gCurrent{0};

} // namespace

const std::vector<Language>& languages() {
    static const std::vector<Language> list = [] {
        std::vector<Language> v;
        for (const Pack& p : kPacks) v.push_back(p.language);
        return v;
    }();
    return list;
}

void setLanguage(const std::string& code) {
    for (size_t i = 0; i < kPackCount; ++i) {
        if (code == kPacks[i].language.code) {
            gCurrent = i;
            return;
        }
    }
    gCurrent = 0;
}

std::string currentLanguage() { return kPacks[gCurrent.load()].language.code; }

std::string systemLanguage() {
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
    if (LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), name, LOCALE_NAME_MAX_LENGTH, 0) > 0) {
        const std::string code = toUtf8(std::wstring(name).substr(0, 2));
        for (const Pack& p : kPacks) {
            if (code == p.language.code) return code;
        }
    }
    return "en";
}

const char* tr(S id) { return tables()[gCurrent.load()][size_t(id)]; }

std::string trf(S id, ...) {
    const char* format = tr(id);
    va_list args;
    va_start(args, id);
    va_list copy;
    va_copy(copy, args);
    const int n = vsnprintf(nullptr, 0, format, copy);
    va_end(copy);
    std::string out;
    if (n > 0) {
        out.resize(size_t(n));
        vsnprintf(out.data(), size_t(n) + 1, format, args);
    }
    va_end(args);
    return out;
}

bool isOutputFolderName(const std::wstring& name) {
    auto lower = [](std::wstring s) {
        for (auto& c : s) c = wchar_t(towlower(c));
        return s;
    };
    const std::wstring wanted = lower(name);
    for (const Table& t : tables()) {
        if (lower(fromUtf8(t[size_t(S::OutputFolderName)])) == wanted) return true;
    }
    return false;
}

} // namespace mr
