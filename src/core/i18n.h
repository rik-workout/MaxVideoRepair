// Translations. Strings are identified by name, so a misspelt name does not compile.
// Text lives in src/i18n/<language>.inc; a string missing from a language shows in English.
#pragma once
#include <string>
#include <vector>

namespace mr {

enum class S {
#define X(id, text) id,
#include "../i18n/en.inc"
#undef X
    Count
};

struct Language {
    const char* code;
    const char* nativeName;
};

const std::vector<Language>& languages();

// Unknown codes select English. May be called at any time: text already on screen simply changes on the next frame.
void setLanguage(const std::string& code);
std::string currentLanguage();

// The code of the Windows display language if the program has it, otherwise "en".
std::string systemLanguage();

const char* tr(S id);

// printf-style formatting of a translated string.
std::string trf(S id, ...);

// True for the "Repaired" folder name in any language: those folders hold results, never input.
bool isOutputFolderName(const std::wstring& name);

} // namespace mr
