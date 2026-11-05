#include "ui.h"

#include <d3d11.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <windows.h>

#include <cmath>
#include <fstream>
#include <map>

#include "../version.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "report.h"

namespace app {

namespace {

// Icons from the system font Segoe MDL2 Assets
constexpr const char* kIconAdd = "\xEE\x9C\x90";       // E710
constexpr const char* kIconFolder = "\xEE\xA2\xB7";    // E8B7
constexpr const char* kIconDelete = "\xEE\x9D\x8D";    // E74D
constexpr const char* kIconPlay = "\xEE\x9D\xA8";      // E768
constexpr const char* kIconStop = "\xEE\x9C\x9A";      // E71A
constexpr const char* kIconCheck = "\xEE\x9C\xBE";     // E73E
constexpr const char* kIconWarn = "\xEE\x9E\xBA";      // E7BA
constexpr const char* kIconError = "\xEE\xAE\x90";     // EB90
constexpr const char* kIconVideo = "\xEE\x9C\x94";     // E714
constexpr const char* kIconSettings = "\xEE\x9C\x93";  // E713
constexpr const char* kIconSync = "\xEE\xA2\x95";      // E895
constexpr const char* kIconOpen = kIconFolder;
constexpr const char* kIconClock = "\xEE\xA0\xA3";     // E823
constexpr const char* kIconRight = "\xEE\x9D\xAC";     // E76C
constexpr const char* kIconDown = "\xEE\x9C\x8D";      // E70D
constexpr const char* kIconRefresh = "\xEE\x9C\xAC";   // E72C
constexpr const char* kIconBroken = "\xEE\xA2\xA9";    // E8A9
constexpr const char* kIconSource = "\xEE\xA2\xB9";    // E8B9
constexpr const char* kIconDownload = "\xEE\xA2\x96";  // E896
constexpr const char* kIconFeedback = "\xEE\xB4\x95";  // ED15
constexpr const char* kIconInfo = "\xEE\xA5\x86";      // E946
constexpr const char* kIconCopy = "\xEE\xA3\x88";      // E8C8
constexpr const char* kIconSave = "\xEE\x9D\x8E";      // E74E
constexpr const char* kIconLink = "\xEE\x9C\x9B";      // E71B
constexpr const char* kIconMail = "\xEE\x9C\x95";      // E715
constexpr const char* kIconClose = "\xEE\xA2\xBB";     // E8BB

// Palette
const ImU32 kBg = IM_COL32(14, 16, 22, 255);
const ImU32 kCard = IM_COL32(22, 25, 34, 255);
const ImU32 kCardHover = IM_COL32(30, 34, 46, 255);
const ImU32 kCardSel = IM_COL32(38, 44, 66, 255);
const ImU32 kLine = IM_COL32(40, 45, 60, 255);
const ImU32 kText = IM_COL32(231, 234, 240, 255);
const ImU32 kDim = IM_COL32(139, 147, 167, 255);
const ImU32 kAccent = IM_COL32(108, 140, 255, 255);
const ImU32 kAccentHover = IM_COL32(125, 155, 255, 255);
const ImU32 kAccent2 = IM_COL32(142, 108, 255, 255);
const ImU32 kGreen = IM_COL32(61, 214, 140, 255);
const ImU32 kAmber = IM_COL32(245, 184, 75, 255);
const ImU32 kRed = IM_COL32(242, 101, 106, 255);

ImVec4 col(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }
ImU32 withAlpha(ImU32 c, int a) { return (c & 0x00FFFFFF) | (ImU32(a) << 24); }

const char* statusIcon(RepairStatus s) {
    switch (s) {
        case RepairStatus::Pending: return kIconClock;
        case RepairStatus::Working: return kIconSync;
        case RepairStatus::Done: return kIconCheck;
        case RepairStatus::DoneWithWarnings: return kIconWarn;
        case RepairStatus::Failed: return kIconError;
        case RepairStatus::Cancelled: return kIconStop;
    }
    return kIconClock;
}

ImU32 statusColor(RepairStatus s) {
    switch (s) {
        case RepairStatus::Pending: return kDim;
        case RepairStatus::Working: return kAccent;
        case RepairStatus::Done: return kGreen;
        case RepairStatus::DoneWithWarnings: return kAmber;
        case RepairStatus::Failed: return kRed;
        case RepairStatus::Cancelled: return kDim;
    }
    return kDim;
}

// Text with an ellipsis, so that long file names stay inside their row.
void drawTextClipped(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 color, const std::string& text, float maxW) {
    ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.f, text.c_str());
    if (ts.x <= maxW) {
        dl->AddText(font, size, pos, color, text.c_str());
        return;
    }
    std::string s = text;
    while (!s.empty()) {
        // Remove a whole UTF-8 character
        size_t cut = s.size() - 1;
        while (cut > 0 && (u8(s[cut]) & 0xC0) == 0x80) --cut;
        s.resize(cut);
        std::string t = s + "…";
        if (font->CalcTextSizeA(size, FLT_MAX, 0.f, t.c_str()).x <= maxW) {
            dl->AddText(font, size, pos, color, t.c_str());
            return;
        }
    }
}

void openInExplorer(const fs::path& file) {
    std::wstring args = L"/select,\"" + file.wstring() + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}

void openFile(const fs::path& file) {
    ShellExecuteW(nullptr, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void openUrl(const std::wstring& url) {
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// A text file from the program folder; the copy on the project page if it is not there.
void openDocument(const wchar_t* name, const char* webPath) {
    const fs::path local = exeDirectory() / name;
    std::error_code ec;
    if (fs::exists(local, ec)) ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + local.wstring() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    else openUrl(fromUtf8(std::string(MR_REPO_URL "/blob/main/") + webPath));
}

bool copyToClipboard(void* hwnd, const std::string& text) {
    const std::wstring wide = fromUtf8(text);
    if (!OpenClipboard(static_cast<HWND>(hwnd))) return false;
    EmptyClipboard();
    bool ok = false;
    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (wide.size() + 1) * sizeof(wchar_t))) {
        memcpy(GlobalLock(mem), wide.c_str(), (wide.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(mem);
        ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
        if (!ok) GlobalFree(mem);
    }
    CloseClipboard();
    return ok;
}

std::vector<fs::path> showDialog(void* hwnd, bool folders, const std::string& title) {
    std::vector<fs::path> out;
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg)))) return out;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    opts |= FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
    if (folders) opts |= FOS_PICKFOLDERS;
    dlg->SetOptions(opts);
    dlg->SetTitle(fromUtf8(title).c_str());
    if (!folders) {
        const std::wstring videos = fromUtf8(tr(S::FilterVideos));
        const std::wstring all = fromUtf8(tr(S::FilterAll));
        COMDLG_FILTERSPEC spec[] = {{videos.c_str(), L"*.mp4;*.mov;*.m4v;*.3gp;*.mkv;*.webm;*.ts;*.m2ts;*.mts;*.m2t;*.flv;*.avi;*.insv;*.lrv"}, {all.c_str(), L"*.*"}};
        dlg->SetFileTypes(2, spec);
    }
    if (SUCCEEDED(dlg->Show(static_cast<HWND>(hwnd)))) {
        IShellItemArray* items = nullptr;
        if (SUCCEEDED(dlg->GetResults(&items))) {
            DWORD n = 0;
            items->GetCount(&n);
            for (DWORD i = 0; i < n; ++i) {
                IShellItem* it = nullptr;
                if (SUCCEEDED(items->GetItemAt(i, &it))) {
                    PWSTR name = nullptr;
                    if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
                        out.emplace_back(name);
                        CoTaskMemFree(name);
                    }
                    it->Release();
                }
            }
            items->Release();
        }
    }
    dlg->Release();
    return out;
}

fs::path saveDialog(void* hwnd, const std::string& title, const wchar_t* defaultName) {
    fs::path out;
    IFileSaveDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg)))) return out;
    dlg->SetTitle(fromUtf8(title).c_str());
    dlg->SetFileName(defaultName);
    COMDLG_FILTERSPEC spec[] = {{L"Text", L"*.txt"}};
    dlg->SetFileTypes(1, spec);
    dlg->SetDefaultExtension(L"txt");
    if (SUCCEEDED(dlg->Show(static_cast<HWND>(hwnd)))) {
        IShellItem* it = nullptr;
        if (SUCCEEDED(dlg->GetResult(&it))) {
            PWSTR name = nullptr;
            if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
                out = name;
                CoTaskMemFree(name);
            }
            it->Release();
        }
    }
    dlg->Release();
    return out;
}

float buttonWidth(const char* label, ImFont* iconFont, const char* icon) {
    const float fs = ImGui::GetFontSize();
    const float iconW = iconFont->CalcTextSizeA(fs, FLT_MAX, 0.f, icon).x;
    const float textW = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0.f, label).x;
    return iconW + (label[0] ? fs * 0.5f : 0.f) + textW + fs * 1.5f;
}

// The program icon in miniature (tools/make_icon.py): a play button mended with a gold seam.
void drawLogo(ImDrawList* dl, ImVec2 p, float size, float rounding) {
    const auto at = [&](float u, float v) { return ImVec2(p.x + u * size, p.y + v * size); };
    const ImU32 gold = IM_COL32(255, 186, 56, 255);
    const ImVec2 end(p.x + size, p.y + size);
    const int firstVertex = dl->VtxBuffer.Size;
    dl->AddRectFilled(p, end, IM_COL32_WHITE, rounding);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, firstVertex, dl->VtxBuffer.Size, p, end, IM_COL32(51, 69, 250, 255), IM_COL32(128, 33, 219, 255));
    dl->AddTriangleFilled(at(0.28f, 0.19f), at(0.84f, 0.5f), at(0.28f, 0.81f), IM_COL32(245, 246, 255, 255));
    const ImVec2 seam[] = {at(0.525f, 0.30f), at(0.475f, 0.395f), at(0.585f, 0.475f), at(0.445f, 0.625f), at(0.54f, 0.70f)};
    dl->AddPolyline(seam, 5, IM_COL32(18, 13, 71, 255), ImDrawFlags_None, size * 0.09f);
    dl->AddPolyline(seam, 5, gold, ImDrawFlags_None, size * 0.05f);
    const ImVec2 c = at(0.79f, 0.22f);
    const float r = size * 0.15f, k = r * 0.24f;
    const ImVec2 spark[] = {{c.x, c.y - r}, {c.x + k, c.y - k}, {c.x + r, c.y}, {c.x + k, c.y + k}, {c.x, c.y + r}, {c.x - k, c.y + k}, {c.x - r, c.y}, {c.x - k, c.y - k}};
    dl->AddConcavePolyFilled(spark, 8, gold);
}

// A button with an icon
bool iconButton(const char* icon, const char* label, ImFont* iconFont, ImU32 fill, ImU32 fillHover, ImU32 textCol, ImVec2 size, bool disabled = false) {
    ImGui::PushID(label);
    ImGui::PushID(icon);
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGuiStyle& st = ImGui::GetStyle();
    float h = size.y > 0 ? size.y : ImGui::GetFontSize() + st.FramePadding.y * 2.f;
    ImFont* font = ImGui::GetFont();
    float fs = ImGui::GetFontSize();
    float iconW = iconFont->CalcTextSizeA(fs, FLT_MAX, 0.f, icon).x;
    float textW = font->CalcTextSizeA(fs, FLT_MAX, 0.f, label).x;
    float gap = label[0] ? fs * 0.5f : 0.f;
    float w = size.x > 0 ? size.x : iconW + gap + textW + fs * 1.5f;
    ImGui::InvisibleButton("##btn", ImVec2(w, h));
    bool hovered = ImGui::IsItemHovered() && !disabled;
    bool pressed = ImGui::IsItemClicked() && !disabled;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 bg = hovered ? fillHover : fill;
    if (disabled) bg = withAlpha(bg, 90);
    dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), bg, fs * 0.45f);
    ImU32 tc = disabled ? withAlpha(textCol, 110) : textCol;
    float cx = pos.x + (w - (iconW + gap + textW)) * 0.5f;
    float cy = pos.y + (h - fs) * 0.5f;
    if (icon == kIconFolder) {
        // The folder is drawn by hand: this sign reads poorly in the system icon font.
        float s = iconW;
        float x0 = cx, y0 = cy + fs * 0.2f, x1 = cx + s, y1 = cy + fs * 0.92f;
        float t = std::max(1.0f, fs * 0.075f);
        dl->PathClear();
        dl->PathLineTo(ImVec2(x0, y1));
        dl->PathLineTo(ImVec2(x0, y0));
        dl->PathLineTo(ImVec2(x0 + s * 0.38f, y0));
        dl->PathLineTo(ImVec2(x0 + s * 0.5f, y0 + fs * 0.13f));
        dl->PathLineTo(ImVec2(x1, y0 + fs * 0.13f));
        dl->PathLineTo(ImVec2(x1, y1));
        dl->PathStroke(tc, ImDrawFlags_Closed, t);
    } else {
        dl->AddText(iconFont, fs, ImVec2(cx, cy + fs * 0.06f), tc, icon);
    }
    dl->AddText(font, fs, ImVec2(cx + iconW + gap, cy), tc, label);
    ImGui::PopID();
    ImGui::PopID();
    return pressed;
}

// Buttons in a row that wrap to the next line when the translated text does not fit.
bool flowButton(const char* icon, const char* label, ImFont* iconFont, ImU32 fill, ImU32 hover, ImU32 text, float height, bool& first, bool disabled = false) {
    const float w = buttonWidth(label, iconFont, icon);
    if (!first) {
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        ImGui::SameLine();
        if (ImGui::GetCursorPosX() + w > ImGui::GetWindowContentRegionMax().x) {
            ImGui::NewLine();
        } else {
            (void)gap;
        }
    }
    first = false;
    return iconButton(icon, label, iconFont, fill, hover, text, ImVec2(w, height), disabled);
}

void dimText(const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, col(kDim));
    ImGui::PushTextWrapPos(0.f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void colorText(ImU32 color, const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, col(color));
    ImGui::PushTextWrapPos(0.f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

std::string describeInband(const MovieInfo& m) {
    std::string s;
    const auto& i = m.inband;
    auto add = [&](const std::string& part) {
        if (!s.empty()) s += " · ";
        s += part;
    };
    if (!i.x264Version.empty()) add(trf(S::InbandX264, i.x264Version.substr(0, i.x264Version.find(' ')).c_str()));
    if (i.slicesPerFrame > 1) add(trf(S::InbandSlices, i.slicesPerFrame));
    if (!i.lavc.empty()) add(trf(S::InbandAudio, i.lavc.c_str()));
    if (i.usesAud) add(tr(S::InbandAud));
    if (s.empty()) s = tr(S::InbandNone);
    return s;
}

// Font files shared by all sizes: the CJK ones are large, so each is kept in memory once.
struct FontFile {
    std::vector<char> data;
};

const FontFile* loadFontFile(const fs::path& path) {
    static std::map<std::wstring, FontFile> cache;
    auto it = cache.find(path.wstring());
    if (it != cache.end()) return it->second.data.empty() ? nullptr : &it->second;
    FontFile& file = cache[path.wstring()];
    std::ifstream in(path, std::ios::binary);
    if (in) file.data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return file.data.empty() ? nullptr : &file;
}

} // namespace

Ui::Ui(App& app, ID3D11Device* device, void* hwnd) : app_(app), device_(device), hwnd_(hwnd) {}

Ui::~Ui() {
    if (thumbSrv_) thumbSrv_->Release();
}

void Ui::loadFonts(float dpi) {
    dpi_ = dpi;
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    wchar_t winDir[MAX_PATH];
    GetWindowsDirectoryW(winDir, MAX_PATH);
    const fs::path fonts = fs::path(winDir) / L"Fonts";

    auto addFromFile = [&](const wchar_t* file, float size, bool merge) -> ImFont* {
        const FontFile* data = loadFontFile(fonts / file);
        if (!data) return nullptr;
        ImFontConfig cfg;
        cfg.FontDataOwnedByAtlas = false;
        cfg.MergeMode = merge;
        cfg.OversampleH = merge ? 1 : 2;
        cfg.OversampleV = merge ? 1 : 2;
        return io.Fonts->AddFontFromMemoryTTF(const_cast<char*>(data->data.data()), int(data->data.size()), size, &cfg);
    };
    // Glyphs load on demand, in this order. Icons come first among the extras: they are used everywhere.
    // CJK fonts cover the Chinese and Japanese interface and also any file name in those languages.
    const bool japanese = currentLanguage() == "ja";
    auto addExtras = [&](float size) {
        addFromFile(L"segmdl2.ttf", size, true);
        addFromFile(japanese ? L"YuGothM.ttc" : L"msyh.ttc", size, true);
        addFromFile(japanese ? L"msyh.ttc" : L"YuGothM.ttc", size, true);
        addFromFile(L"malgun.ttf", size, true);
        addFromFile(L"seguisym.ttf", size, true);
    };
    fonts_.body = addFromFile(L"segoeui.ttf", 17.f, false);
    if (fonts_.body) addExtras(17.f);
    fonts_.medium = addFromFile(L"seguisb.ttf", 17.f, false);
    if (fonts_.medium) addExtras(17.f);
    fonts_.title = addFromFile(L"seguisb.ttf", 24.f, false);
    if (fonts_.title) addExtras(24.f);
    if (!fonts_.body) fonts_.body = io.Fonts->AddFontDefault();
    if (!fonts_.medium) fonts_.medium = fonts_.body;
    if (!fonts_.title) fonts_.title = fonts_.body;
    fonts_.icon = fonts_.body;
    io.FontDefault = fonts_.body;
}

void Ui::applyTheme(float dpi) {
    dpi_ = dpi;
    ImGuiStyle& s = ImGui::GetStyle();
    // Starts from clean sizes: moving to a monitor with another scale calls this again.
    s = ImGuiStyle();
    ImGui::StyleColorsDark();
    s.WindowPadding = ImVec2(0, 0);
    s.WindowBorderSize = 0;
    s.ChildBorderSize = 0;
    s.FramePadding = ImVec2(10, 6);
    s.ItemSpacing = ImVec2(8, 8);
    s.ScrollbarSize = 10;
    s.ScrollbarRounding = 8;
    s.GrabRounding = 6;
    s.FrameRounding = 7;
    s.PopupRounding = 10;
    s.WindowRounding = 0;
    s.ChildRounding = 10;
    s.PopupBorderSize = 1;
    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = col(kBg);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = col(IM_COL32(28, 32, 44, 255));
    c[ImGuiCol_Border] = col(kLine);
    c[ImGuiCol_Text] = col(kText);
    c[ImGuiCol_TextDisabled] = col(kDim);
    c[ImGuiCol_FrameBg] = col(IM_COL32(32, 36, 48, 255));
    c[ImGuiCol_FrameBgHovered] = col(IM_COL32(42, 47, 62, 255));
    c[ImGuiCol_FrameBgActive] = col(IM_COL32(48, 54, 72, 255));
    c[ImGuiCol_Button] = col(IM_COL32(40, 45, 60, 255));
    c[ImGuiCol_ButtonHovered] = col(IM_COL32(52, 58, 78, 255));
    c[ImGuiCol_ButtonActive] = col(IM_COL32(62, 70, 94, 255));
    c[ImGuiCol_Header] = col(IM_COL32(40, 45, 60, 255));
    c[ImGuiCol_HeaderHovered] = col(IM_COL32(52, 58, 78, 255));
    c[ImGuiCol_HeaderActive] = col(IM_COL32(62, 70, 94, 255));
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = col(IM_COL32(58, 64, 84, 255));
    c[ImGuiCol_ScrollbarGrabHovered] = col(IM_COL32(74, 82, 106, 255));
    c[ImGuiCol_ScrollbarGrabActive] = col(kAccent);
    c[ImGuiCol_SliderGrab] = col(kAccent);
    c[ImGuiCol_SliderGrabActive] = col(kAccent2);
    c[ImGuiCol_CheckMark] = col(kAccent);
    c[ImGuiCol_PlotHistogram] = col(kAccent);
    c[ImGuiCol_TitleBg] = col(IM_COL32(22, 25, 34, 255));
    c[ImGuiCol_TitleBgActive] = col(IM_COL32(32, 36, 48, 255));
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.55f);
    s.ScaleAllSizes(dpi);
    s.FontScaleDpi = dpi;
}

void Ui::pickFiles(Intent intent) {
    auto r = showDialog(hwnd_, false, tr(intent == Intent::Broken ? S::DlgBrokenFiles : S::DlgSourceFiles));
    if (!r.empty()) app_.addPaths(r, intent);
}

void Ui::pickFolder(Intent intent) {
    auto r = showDialog(hwnd_, true, tr(intent == Intent::Broken ? S::DlgBrokenFolder : S::DlgSourceFolder));
    if (!r.empty()) app_.addPaths(r, intent);
}

void Ui::onDrop(const std::vector<fs::path>& paths, float x, float y) {
    Intent intent = Intent::Auto;
    if (x >= brokenX0_ && x <= brokenX1_) intent = Intent::Broken;
    else if (x >= sourcesX0_ && x <= sourcesX1_) intent = Intent::Source;
    (void)y;
    app_.addPaths(paths, intent);
}

void Ui::openTestDialog(const std::string& name) {
    if (name == "settings") settingsOpen_ = true;
    else if (name == "updates") updatesOpen_ = true;
    else if (name == "report") reportOpen_ = true;
    else if (name == "about") aboutOpen_ = true;
}

void Ui::drawDropHint(const char* icon, const char* title, const char* hint) {
    ImVec2 avail = ImGui::GetContentRegionAvail();
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float fs = ImGui::GetFontSize();
    float cy = pos.y + avail.y * 0.36f;
    float iconSize = fs * 3.0f;
    ImVec2 is = fonts_.body->CalcTextSizeA(iconSize, FLT_MAX, 0.f, icon);
    dl->AddText(fonts_.body, iconSize, ImVec2(pos.x + (avail.x - is.x) * 0.5f, cy), withAlpha(kAccent, 200), icon);
    cy += iconSize + fs * 0.6f;
    float wrap = avail.x - fs * 1.5f;
    ImVec2 ts = fonts_.medium->CalcTextSizeA(fs * 1.1f, FLT_MAX, wrap, title);
    dl->AddText(fonts_.medium, fs * 1.1f, ImVec2(pos.x + (avail.x - ts.x) * 0.5f, cy), kText, title, nullptr, wrap);
    cy += ts.y + fs * 0.55f;
    ImVec2 hs = fonts_.body->CalcTextSizeA(fs, FLT_MAX, wrap, hint);
    dl->AddText(fonts_.body, fs, ImVec2(pos.x + (avail.x - hs.x) * 0.5f, cy), kDim, hint, nullptr, wrap);
}

void Ui::drawHeader() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 pos = ImGui::GetCursorScreenPos();
    float fs = ImGui::GetFontSize();
    float h = fs * 3.2f;
    float w = ImGui::GetContentRegionAvail().x;

    float logo = fs * 2.0f;
    ImVec2 lp(pos.x, pos.y + (h - logo) * 0.5f);
    drawLogo(dl, lp, logo, fs * 0.5f);

    float tx = lp.x + logo + fs * 0.7f;
    float titleFs = fs * 1.41f;
    dl->AddText(fonts_.title, titleFs, ImVec2(tx, pos.y + h * 0.5f - titleFs * 0.92f), kText, "Max Video Repair");
    dl->AddText(fonts_.body, fs * 0.9f, ImVec2(tx, pos.y + h * 0.5f + fs * 0.1f), kDim, tr(S::AppTagline));

    // On the right: updates, report, about, settings
    const float btnH = fs * 2.2f;
    const float y = pos.y + (h - btnH) * 0.5f;
    const float gap = fs * 0.35f;
    const char* updates = tr(S::Updates);
    const char* report = tr(S::ReportProblem);
    const float wUpdates = buttonWidth(updates, fonts_.icon, kIconDownload);
    const float wReport = buttonWidth(report, fonts_.icon, kIconFeedback);
    const float wIcon = fs * 2.4f;
    float x = pos.x + w - wIcon;
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    if (iconButton(kIconSettings, "", fonts_.icon, IM_COL32(0, 0, 0, 0), kCardHover, kDim, ImVec2(wIcon, btnH))) settingsOpen_ = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr(S::Settings));
    x -= wIcon + gap;
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    if (iconButton(kIconInfo, "", fonts_.icon, IM_COL32(0, 0, 0, 0), kCardHover, kDim, ImVec2(wIcon, btnH))) aboutOpen_ = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr(S::About));
    x -= wReport + gap;
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    if (iconButton(kIconFeedback, report, fonts_.icon, kCard, kCardHover, kText, ImVec2(wReport, btnH))) reportOpen_ = true;
    x -= wUpdates + gap;
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    if (iconButton(kIconDownload, updates, fonts_.icon, kCard, kCardHover, kText, ImVec2(wUpdates, btnH))) {
        updatesOpen_ = true;
        const UpdateStage stage = app_.updateView().stage;
        if (stage == UpdateStage::Idle || stage == UpdateStage::UpToDate || stage == UpdateStage::Failed) app_.checkForUpdates();
    }
}

void Ui::drawBrokenRow(const BrokenPtr& item, float width) {
    ImGui::PushID(int(item->id));
    float fs = ImGui::GetFontSize();
    float rowH = fs * 3.75f;
    ImVec2 pos = ImGui::GetCursorScreenPos();
    bool selected = selectedId_ == item->id;
    ImGui::InvisibleButton("##row", ImVec2(width, rowH));
    bool hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked()) selectedId_ = item->id;

    RepairStatus st;
    std::string stage, message;
    std::string chosenName;
    {
        std::lock_guard<std::mutex> lk(item->m);
        st = item->outcome.status;
        stage = item->stage;
        message = item->outcome.message;
        if (item->outcome.chosen >= 0 && size_t(item->outcome.chosen) < item->outcome.candidates.size()) {
            chosenName = pathUtf8(item->outcome.candidates[size_t(item->outcome.chosen)].reference->path.filename());
        }
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 bg = selected ? kCardSel : (hovered ? kCardHover : kCard);
    dl->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + rowH), bg, fs * 0.55f);
    if (selected) dl->AddRectFilled(pos, ImVec2(pos.x + fs * 0.2f, pos.y + rowH), kAccent, fs * 0.1f);

    // Status icon
    ImU32 sc = statusColor(st);
    float iconBox = fs * 2.2f;
    ImVec2 ib(pos.x + fs * 0.6f, pos.y + (rowH - iconBox) * 0.5f);
    dl->AddRectFilled(ib, ImVec2(ib.x + iconBox, ib.y + iconBox), withAlpha(sc, 34), fs * 0.5f);
    const char* icon = statusIcon(st);
    ImVec2 is = fonts_.body->CalcTextSizeA(fs, FLT_MAX, 0.f, icon);
    dl->AddText(fonts_.body, fs, ImVec2(ib.x + (iconBox - is.x) * 0.5f, ib.y + (iconBox - is.y) * 0.5f), sc, icon);

    float tx = ib.x + iconBox + fs * 0.65f;
    float maxW = pos.x + width - tx - fs * 0.6f;
    std::string name = pathUtf8(item->path.filename());
    drawTextClipped(dl, fonts_.medium, fs, ImVec2(tx, pos.y + fs * 0.45f), kText, name, maxW - fs * 4.5f);

    std::string sizeText = humanSize(item->info->fileSize);
    ImVec2 szs = fonts_.body->CalcTextSizeA(fs * 0.88f, FLT_MAX, 0.f, sizeText.c_str());
    dl->AddText(fonts_.body, fs * 0.88f, ImVec2(pos.x + width - szs.x - fs * 0.7f, pos.y + fs * 0.55f), kDim, sizeText.c_str());

    std::string second;
    ImU32 secondCol = kDim;
    if (st == RepairStatus::Working) {
        second = stage.empty() ? tr(S::StatusWorking) : stage;
        secondCol = kAccent;
    } else if (item->queued.load()) {
        second = tr(S::StatusQueued);
    } else if (st == RepairStatus::Done) {
        // A remuxed file has no sample, so its own message is shown.
        second = chosenName.empty() ? message : trf(S::StatusDoneSample, chosenName.c_str());
        secondCol = kGreen;
    } else if (st == RepairStatus::DoneWithWarnings) {
        second = message;
        secondCol = kAmber;
    } else if (st == RepairStatus::Failed) {
        second = message;
        secondCol = kRed;
    } else if (st == RepairStatus::Cancelled) {
        second = tr(S::Cancelled);
    } else {
        if (!item->info->otherContainer.empty()) {
            second = tr(S::NoSampleNeeded);
        } else if (!item->ranking.empty()) {
            second = trf(S::RowSample, pathUtf8(item->ranking.front().reference->path.filename()).c_str(), item->ranking.front().metaScore);
        } else {
            second = item->info->problem;
        }
    }
    drawTextClipped(dl, fonts_.body, fs * 0.88f, ImVec2(tx, pos.y + fs * 1.92f), secondCol, second, maxW);

    if (st == RepairStatus::Working) {
        float p = std::clamp(item->progress.load(), 0.f, 1.f);
        float barY = pos.y + rowH - fs * 0.22f;
        float x0 = pos.x + fs * 0.3f, x1 = pos.x + width - fs * 0.3f;
        dl->AddRectFilled(ImVec2(x0, barY), ImVec2(x1, barY + fs * 0.12f), withAlpha(kAccent, 40), fs * 0.1f);
        dl->AddRectFilled(ImVec2(x0, barY), ImVec2(x0 + (x1 - x0) * p, barY + fs * 0.12f), kAccent, fs * 0.1f);
    }

    if (ImGui::BeginPopupContextItem("rowmenu")) {
        selectedId_ = item->id;
        bool working = st == RepairStatus::Working;
        if (ImGui::MenuItem(tr(S::MenuRepair), nullptr, false, !working && !item->queued.load())) app_.startOne(item);
        if (ImGui::MenuItem(tr(S::MenuCancel), nullptr, false, working || item->queued.load())) app_.cancelOne(item);
        if (ImGui::MenuItem(tr(S::MenuShow))) openInExplorer(item->path);
        ImGui::Separator();
        if (ImGui::MenuItem(tr(S::MenuRemove), nullptr, false, !working)) app_.removeBroken(item->id);
        ImGui::EndPopup();
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + rowH + fs * 0.35f));
}

void Ui::drawBrokenPanel(float w, float h) {
    ImVec2 pos = ImGui::GetCursorScreenPos();
    brokenX0_ = pos.x;
    brokenX1_ = pos.x + w;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float fs = ImGui::GetFontSize();
    dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), IM_COL32(18, 20, 28, 255), fs * 0.75f);

    float pad = fs * 0.9f;
    ImGui::SetCursorScreenPos(ImVec2(pos.x + pad, pos.y + pad * 0.8f));
    ImGui::BeginGroup();
    ImGui::PushFont(fonts_.medium, 0.f);
    ImGui::TextUnformatted(tr(S::PanelBroken));
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::TextDisabled("%d", int(app_.broken().size()));
    ImGui::EndGroup();

    float btnH = fs * 1.9f;
    float bx = pos.x + w - pad - fs * 2.2f * 2.f - fs * 0.4f;
    ImGui::SetCursorScreenPos(ImVec2(bx, pos.y + pad * 0.55f));
    // The samples panel has the same two buttons: without a scope of their own they would share IDs.
    ImGui::PushID("broken");
    if (iconButton(kIconAdd, "", fonts_.icon, kCard, kCardHover, kText, ImVec2(fs * 2.2f, btnH))) pickFiles(Intent::Broken);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr(S::TipAddFiles));
    ImGui::SameLine(0, fs * 0.4f);
    if (iconButton(kIconFolder, "", fonts_.icon, kCard, kCardHover, kText, ImVec2(fs * 2.2f, btnH))) pickFolder(Intent::Broken);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr(S::TipAddFolder));
    ImGui::PopID();

    float top = pos.y + pad * 0.55f + btnH + fs * 0.5f;
    ImGui::SetCursorScreenPos(ImVec2(pos.x + pad * 0.7f, top));
    ImGui::BeginChild("broken_list", ImVec2(w - pad * 1.4f, pos.y + h - top - pad * 0.5f), 0, 0);
    if (app_.broken().empty()) {
        drawDropHint(kIconBroken, tr(S::DropBrokenTitle), tr(S::DropBrokenHint));
    } else {
        float rowW = ImGui::GetContentRegionAvail().x - fs * 0.2f;
        for (const auto& item : app_.broken()) drawBrokenRow(item, rowW);
        ImGui::Dummy(ImVec2(1, 1));
    }
    ImGui::EndChild();
    ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + h));
}

void Ui::drawSourcesPanel(float w, float h) {
    ImVec2 pos = ImGui::GetCursorScreenPos();
    sourcesX0_ = pos.x;
    sourcesX1_ = pos.x + w;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float fs = ImGui::GetFontSize();
    dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), IM_COL32(18, 20, 28, 255), fs * 0.75f);

    float pad = fs * 0.9f;
    ImGui::SetCursorScreenPos(ImVec2(pos.x + pad, pos.y + pad * 0.8f));
    ImGui::BeginGroup();
    ImGui::PushFont(fonts_.medium, 0.f);
    ImGui::TextUnformatted(tr(S::PanelSources));
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::TextDisabled("%d", int(app_.sources().size()));
    ImGui::EndGroup();

    float btnH = fs * 1.9f;
    float bx = pos.x + w - pad - fs * 2.2f * 2.f - fs * 0.4f;
    ImGui::SetCursorScreenPos(ImVec2(bx, pos.y + pad * 0.55f));
    ImGui::PushID("sources");
    if (iconButton(kIconAdd, "", fonts_.icon, kCard, kCardHover, kText, ImVec2(fs * 2.2f, btnH))) pickFiles(Intent::Source);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr(S::TipAddFiles));
    ImGui::SameLine(0, fs * 0.4f);
    if (iconButton(kIconFolder, "", fonts_.icon, kCard, kCardHover, kText, ImVec2(fs * 2.2f, btnH))) pickFolder(Intent::Source);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr(S::TipAddFolder));
    ImGui::PopID();

    float top = pos.y + pad * 0.55f + btnH + fs * 0.5f;
    ImGui::SetCursorScreenPos(ImVec2(pos.x + pad * 0.7f, top));
    ImGui::BeginChild("sources_list", ImVec2(w - pad * 1.4f, pos.y + h - top - pad * 0.5f), 0, 0);
    if (app_.sources().empty()) {
        drawDropHint(kIconSource, tr(S::DropSourcesTitle), tr(S::DropSourcesHint));
    } else {
        float rowW = ImGui::GetContentRegionAvail().x - fs * 0.2f;
        for (auto& g : app_.sourceGroups()) {
            ImGui::PushID(static_cast<const void*>(&g));
            ImVec2 p = ImGui::GetCursorScreenPos();
            float gh = fs * 3.0f;
            ImGui::InvisibleButton("##g", ImVec2(rowW, gh));
            bool hovered = ImGui::IsItemHovered();
            if (ImGui::IsItemClicked()) g.open = !g.open;
            ImDrawList* d2 = ImGui::GetWindowDrawList();
            d2->AddRectFilled(p, ImVec2(p.x + rowW, p.y + gh), hovered ? kCardHover : kCard, fs * 0.55f);
            d2->AddText(fonts_.body, fs * 0.72f, ImVec2(p.x + fs * 0.55f, p.y + (gh - fs * 0.72f) * 0.5f), kDim, g.open ? kIconDown : kIconRight);
            float tx = p.x + fs * 1.6f;
            float maxW = p.x + rowW - tx - fs * 2.6f;
            drawTextClipped(d2, fonts_.medium, fs * 0.95f, ImVec2(tx, p.y + fs * 0.4f), kText, g.title, maxW);
            drawTextClipped(d2, fonts_.body, fs * 0.85f, ImVec2(tx, p.y + fs * 1.55f), kDim, g.subtitle, maxW);
            char cnt[16];
            snprintf(cnt, sizeof cnt, "%d", int(g.files.size()));
            ImVec2 cs = fonts_.medium->CalcTextSizeA(fs * 0.9f, FLT_MAX, 0.f, cnt);
            d2->AddText(fonts_.medium, fs * 0.9f, ImVec2(p.x + rowW - cs.x - fs * 0.7f, p.y + (gh - cs.y) * 0.5f), kAccent, cnt);
            ImGui::PopID();
            ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + gh + fs * 0.3f));

            if (g.open) {
                // A copy: removing from the context menu rebuilds the groups.
                std::vector<MoviePtr> files = g.files;
                MoviePtr toRemove, toBroken;
                for (const auto& f : files) {
                    ImGui::PushID(f.get());
                    ImVec2 fp = ImGui::GetCursorScreenPos();
                    float fh = fs * 1.55f;
                    ImGui::InvisibleButton("##f", ImVec2(rowW, fh));
                    if (ImGui::IsItemHovered()) {
                        ImGui::GetWindowDrawList()->AddRectFilled(fp, ImVec2(fp.x + rowW, fp.y + fh), kCard, fs * 0.3f);
                        ImGui::SetTooltip("%s", pathUtf8(f->path).c_str());
                    }
                    drawTextClipped(ImGui::GetWindowDrawList(), fonts_.body, fs * 0.88f, ImVec2(fp.x + fs * 1.6f, fp.y + fs * 0.25f), kDim,
                                    pathUtf8(f->path.filename()), rowW - fs * 2.2f);
                    if (ImGui::BeginPopupContextItem("srcmenu")) {
                        if (ImGui::MenuItem(tr(S::MenuShow))) openInExplorer(f->path);
                        if (ImGui::MenuItem(tr(S::MenuIsBroken))) toBroken = f;
                        ImGui::Separator();
                        if (ImGui::MenuItem(tr(S::MenuRemoveSample))) toRemove = f;
                        ImGui::EndPopup();
                    }
                    ImGui::PopID();
                }
                ImGui::Dummy(ImVec2(0, fs * 0.2f));
                if (toRemove) app_.removeSource(toRemove->path);
                if (toBroken) app_.moveToBroken(toBroken);
                if (toRemove || toBroken) break;
            }
        }
        ImGui::Dummy(ImVec2(1, 1));
    }
    ImGui::EndChild();
    ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + h));
}

void Ui::updateThumbnail() {
    Thumbnail t;
    if (!app_.takeThumbnail(t)) return;
    if (thumbSrv_) {
        thumbSrv_->Release();
        thumbSrv_ = nullptr;
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = UINT(t.width);
    desc.Height = UINT(t.height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = t.rgba.data();
    init.SysMemPitch = UINT(t.width) * 4;
    ID3D11Texture2D* tex = nullptr;
    if (SUCCEEDED(device_->CreateTexture2D(&desc, &init, &tex)) && tex) {
        device_->CreateShaderResourceView(tex, nullptr, &thumbSrv_);
        tex->Release();
        thumbW_ = t.width;
        thumbH_ = t.height;
        thumbPath_ = t.forPath;
    }
}

void Ui::drawDetailsPanel(float w, float h) {
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float fs = ImGui::GetFontSize();
    dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), IM_COL32(18, 20, 28, 255), fs * 0.75f);

    float pad = fs * 0.9f;
    ImGui::SetCursorScreenPos(ImVec2(pos.x + pad, pos.y + pad * 0.8f));
    ImGui::BeginChild("details", ImVec2(w - pad * 1.5f, h - pad * 1.3f), 0, 0);

    BrokenPtr item;
    for (const auto& b : app_.broken()) {
        if (b->id == selectedId_) item = b;
    }
    if (!item) {
        drawDropHint(kIconVideo, tr(S::DetailsTitle), tr(S::DetailsHint));
        ImGui::EndChild();
        ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + h));
        return;
    }

    RepairOutcome o;
    std::string stage;
    MoviePtr forced;
    {
        std::lock_guard<std::mutex> lk(item->m);
        o = item->outcome;
        stage = item->stage;
        forced = item->forcedReference;
    }
    const MovieInfo& info = *item->info;

    ImGui::PushFont(fonts_.medium, 0.f);
    ImGui::PushTextWrapPos(0.f);
    ImGui::TextUnformatted(pathUtf8(item->path.filename()).c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopFont();

    dimText(humanSize(info.fileSize) + " · " + info.problem);
    dimText(describeInband(info));
    ImGui::Dummy(ImVec2(0, fs * 0.2f));

    // State and actions
    bool working = o.status == RepairStatus::Working;
    bool queued = item->queued.load();
    bool done = o.status == RepairStatus::Done || o.status == RepairStatus::DoneWithWarnings;

    if (working || queued) {
        float p = std::clamp(item->progress.load(), 0.f, 1.f);
        ImVec2 bp = ImGui::GetCursorScreenPos();
        float bw = ImGui::GetContentRegionAvail().x;
        ImDrawList* d = ImGui::GetWindowDrawList();
        d->AddRectFilled(bp, ImVec2(bp.x + bw, bp.y + fs * 0.42f), withAlpha(kAccent, 40), fs * 0.2f);
        d->AddRectFilled(bp, ImVec2(bp.x + bw * p, bp.y + fs * 0.42f), kAccent, fs * 0.2f);
        ImGui::Dummy(ImVec2(bw, fs * 0.5f));
        ImGui::Text("%s · %d%%", stage.empty() ? tr(S::StatusQueued) : stage.c_str(), int(p * 100));
        if (iconButton(kIconStop, tr(S::MenuCancel), fonts_.icon, kCard, kCardHover, kText, ImVec2(0, fs * 2.1f))) app_.cancelOne(item);
    } else if (done) {
        if (thumbWanted_ != o.output) {
            thumbWanted_ = o.output;
            app_.requestThumbnail(o.output);
        }
        if (thumbSrv_ && thumbPath_ == o.output) {
            float iw = ImGui::GetContentRegionAvail().x;
            float ih = iw * float(thumbH_) / float(thumbW_);
            ImVec2 ip = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddImageRounded(ImTextureRef((ImTextureID)thumbSrv_), ip, ImVec2(ip.x + iw, ip.y + ih), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, fs * 0.5f);
            ImGui::Dummy(ImVec2(iw, ih));
        }
        const bool remuxed = o.chosen < 0;
        const bool clean = o.status == RepairStatus::Done;
        colorText(clean ? kGreen : kAmber, clean && !remuxed ? std::string(tr(S::VerifiedOk)) : o.message);
        if (remuxed) {
            // A remuxed file has neither the timing nor the coverage of a rebuilt one.
            dimText(trf(S::DetailFrames, o.timing.frames, humanSize(o.outputSize).c_str()));
        } else {
            dimText(trf(S::DetailTiming, humanTime(o.timing.seconds).c_str(), o.timing.fps, tr(o.timing.constantRate ? S::RateConstant : S::RateVariable), o.timing.frames));
            dimText(trf(S::DetailCoverage, o.coverage * 100.0, humanSize(o.outputSize).c_str()));
        }
        bool first = true;
        if (flowButton(kIconPlay, tr(S::BtnOpenVideo), fonts_.icon, kAccent, kAccentHover, IM_COL32_WHITE, fs * 2.1f, first)) openFile(o.output);
        if (flowButton(kIconOpen, tr(S::MenuShow), fonts_.icon, kCard, kCardHover, kText, fs * 2.1f, first)) openInExplorer(o.output);
    } else {
        if (o.status == RepairStatus::Failed) colorText(kRed, o.message);
        bool canStart = !app_.sources().empty() || !info.otherContainer.empty();
        bool first = true;
        if (flowButton(kIconPlay, tr(o.status == RepairStatus::Pending ? S::BtnRepairThis : S::BtnRetry), fonts_.icon, kAccent, kAccentHover, IM_COL32_WHITE, fs * 2.1f, first, !canStart)) {
            app_.startOne(item);
        }
        if (flowButton(kIconOpen, tr(S::MenuShow), fonts_.icon, kCard, kCardHover, kText, fs * 2.1f, first)) openInExplorer(item->path);
    }

    // Remuxing needs no sample, so such files have no list.
    static const std::vector<Candidate> kNoCandidates;
    const bool needsReference = info.otherContainer.empty();
    if (needsReference) {
        ImGui::Dummy(ImVec2(0, fs * 0.35f));
        ImGui::PushFont(fonts_.medium, 0.f);
        ImGui::TextUnformatted(tr(S::HeadingCandidates));
        ImGui::PopFont();
    }

    // The list of candidates: with trial results during and after a repair, otherwise preliminary.
    const std::vector<Candidate>& list = !needsReference ? kNoCandidates : (o.candidates.empty() ? item->ranking : o.candidates);
    if (list.empty() && needsReference) dimText(tr(S::NoSamplesYet));

    // One representative per set of settings: there is no point checking the rest of the group.
    std::vector<u64> seen;
    int shown = 0;
    for (size_t i = 0; i < list.size() && shown < 12; ++i) {
        const Candidate& c = list[i];
        if (std::find(seen.begin(), seen.end(), c.groupKey) != seen.end()) continue;
        seen.push_back(c.groupKey);
        ++shown;
        ImGui::PushID(int(i));
        const MovieInfo& r = *c.reference;
        const TrackInfo* v = r.videoTrack();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float rw = ImGui::GetContentRegionAvail().x;
        bool isForced = forced && forced->path == r.path;
        float cardH = fs * 3.55f;
        if (!c.trialNote.empty()) cardH += fs * 1.25f;
        ImGui::InvisibleButton("##c", ImVec2(rw, cardH));
        bool hovered = ImGui::IsItemHovered();
        ImDrawList* d = ImGui::GetWindowDrawList();
        d->AddRectFilled(p, ImVec2(p.x + rw, p.y + cardH), hovered ? kCardHover : kCard, fs * 0.5f);
        if (isForced) d->AddRect(p, ImVec2(p.x + rw, p.y + cardH), kAccent, fs * 0.5f, 0, 1.5f);

        // Score
        int score = c.trial != TrialState::NotTried ? c.finalScore : c.metaScore;
        char sc[8];
        snprintf(sc, sizeof sc, "%d", score);
        ImU32 scoreCol = c.trial == TrialState::Passed ? kGreen : c.trial == TrialState::Failed ? kRed : (score >= 60 ? kAccent : kDim);
        float badge = fs * 2.2f;
        ImVec2 bp(p.x + fs * 0.55f, p.y + fs * 0.55f);
        d->AddRectFilled(bp, ImVec2(bp.x + badge, bp.y + badge), withAlpha(scoreCol, 40), fs * 0.45f);
        ImVec2 ss = fonts_.medium->CalcTextSizeA(fs, FLT_MAX, 0.f, sc);
        d->AddText(fonts_.medium, fs, ImVec2(bp.x + (badge - ss.x) * 0.5f, bp.y + (badge - ss.y) * 0.5f), scoreCol, sc);

        float tx = bp.x + badge + fs * 0.6f;
        float maxW = p.x + rw - tx - fs * 0.5f;
        drawTextClipped(d, fonts_.medium, fs * 0.95f, ImVec2(tx, p.y + fs * 0.42f), kText, pathUtf8(r.path.filename()), maxW);
        std::string line;
        if (v) {
            char size[64];
            snprintf(size, sizeof size, "%d×%d · %s", v->video.width, v->video.height, videoCodecName(v->video.codec, v->fourcc).c_str());
            line = size;
            if (v->hasCtts) line += std::string(" · ") + tr(S::BFrames);
        } else {
            line = tr(S::NoVideo);
        }
        if (!c.reasons.empty()) line += " · " + c.reasons.front();
        drawTextClipped(d, fonts_.body, fs * 0.85f, ImVec2(tx, p.y + fs * 1.72f), kDim, line, maxW);
        if (!c.trialNote.empty()) {
            ImU32 nc = c.trial == TrialState::Passed ? kGreen : c.trial == TrialState::Failed ? kRed : kDim;
            drawTextClipped(d, fonts_.body, fs * 0.85f, ImVec2(tx, p.y + fs * 2.95f), nc, c.trialNote, maxW);
        }
        if (hovered) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(fs * 26.f);
            ImGui::TextUnformatted(pathUtf8(r.path).c_str());
            for (const auto& why : c.reasons) ImGui::BulletText("%s", why.c_str());
            ImGui::TextDisabled("%s", tr(S::ClickToForce));
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        if (ImGui::IsItemClicked() && !working && !queued) {
            std::lock_guard<std::mutex> lk(item->m);
            item->forcedReference = isForced ? nullptr : c.reference;
            forced = item->forcedReference;
        }
        ImGui::PopID();
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + cardH + fs * 0.35f));
    }
    ImGui::Dummy(ImVec2(1, 1));
    if (forced) colorText(kAccent, tr(S::ForcedNote));

    if (!o.log.empty()) {
        ImGui::Dummy(ImVec2(0, fs * 0.2f));
        if (ImGui::CollapsingHeader((std::string(tr(S::Log)) + "###log").c_str())) {
            for (const auto& l : o.log) dimText(l);
        }
    }
    ImGui::EndChild();
    ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + h));
}

void Ui::drawBottomBar() {
    ImVec2 pos = ImGui::GetCursorScreenPos();
    float fs = ImGui::GetFontSize();
    float w = ImGui::GetContentRegionAvail().x;
    float h = fs * 3.1f;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    int total = int(app_.broken().size());
    int done = 0, failed = 0, working = 0;
    float progress = 0.f;
    for (const auto& b : app_.broken()) {
        RepairStatus s = b->status();
        if (s == RepairStatus::Done || s == RepairStatus::DoneWithWarnings) {
            ++done;
            progress += 1.f;
        } else if (s == RepairStatus::Failed) {
            ++failed;
            progress += 1.f;
        } else if (s == RepairStatus::Working) {
            ++working;
            progress += b->progress.load();
        }
    }
    int queued = app_.queuedRepairs();
    bool busy = working > 0 || queued > 0;

    std::string line1, line2;
    if (total == 0) {
        line1 = tr(S::BarAddFiles);
        line2 = tr(S::BarDropHint);
    } else if (busy) {
        line1 = trf(S::BarProgress, done + failed, total);
        line2 = trf(S::BarBusy, working, queued);
    } else {
        line1 = trf(S::BarSummary, total, done);
        if (failed) line1 += trf(S::BarFailed, failed);
        if (app_.sources().empty()) line2 = tr(S::BarNeedSample);
        else line2 = trf(S::BarResult, app_.settings().outputDir.empty() ? trf(S::BarResultDefault, tr(S::OutputFolderName)).c_str() : pathUtf8(app_.settings().outputDir).c_str());
    }
    if (app_.indexingCount() > 0) line2 = trf(S::BarIndexing, app_.indexingCount());

    // The button takes the width its text needs: translations differ a lot in length.
    const char* action = busy ? tr(S::StopAll) : tr(S::RepairAll);
    const float btnW = std::max(fs * 12.2f, buttonWidth(action, fonts_.medium, kIconPlay));
    float barX0 = pos.x + w * 0.42f;
    float barX1 = pos.x + w - btnW - fs * 0.8f;
    float textW = (barX1 > barX0 ? barX0 : barX1) - pos.x - fs;
    drawTextClipped(dl, fonts_.medium, fs, ImVec2(pos.x, pos.y + fs * 0.45f), kText, line1, textW);
    drawTextClipped(dl, fonts_.body, fs * 0.88f, ImVec2(pos.x, pos.y + fs * 1.65f), kDim, line2, textW);

    // Overall progress
    if (total > 0 && barX1 > barX0) {
        float p = progress / float(total);
        float y = pos.y + h * 0.5f - fs * 0.18f;
        dl->AddRectFilled(ImVec2(barX0, y), ImVec2(barX1, y + fs * 0.36f), IM_COL32(40, 45, 60, 255), fs * 0.18f);
        if (p > 0.f) {
            float x = barX0 + (barX1 - barX0) * p;
            dl->AddRectFilledMultiColor(ImVec2(barX0, y), ImVec2(x, y + fs * 0.36f), kAccent, kAccent2, kAccent2, kAccent);
        }
    }

    ImGui::SetCursorScreenPos(ImVec2(pos.x + w - btnW, pos.y + (h - fs * 2.5f) * 0.5f));
    if (busy) {
        if (iconButton(kIconStop, action, fonts_.medium, kRed, IM_COL32(250, 125, 130, 255), IM_COL32_WHITE, ImVec2(btnW, fs * 2.5f))) {
            app_.cancelAll();
        }
    } else {
        bool can = false;
        for (const auto& b : app_.broken()) {
            RepairStatus s = b->status();
            if (s == RepairStatus::Pending || s == RepairStatus::Failed || s == RepairStatus::Cancelled) can = true;
        }
        if (app_.sources().empty()) {
            bool anyOther = false;
            for (const auto& b : app_.broken()) {
                if (!b->info->otherContainer.empty()) anyOther = true;
            }
            can = can && anyOther;
        }
        if (iconButton(kIconPlay, action, fonts_.medium, kAccent, kAccentHover, IM_COL32_WHITE, ImVec2(btnW, fs * 2.5f), !can)) {
            app_.startAll();
        }
    }
}

namespace {

// All dialogs share the same look: a fixed width, centred, with padding.
bool beginDialog(const char* idTitle, float width) {
    ImGui::SetNextWindowSize(ImVec2(width, 0));
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    const float fs = ImGui::GetFontSize();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(fs * 1.2f, fs * 1.1f));
    const bool open = ImGui::BeginPopupModal(idTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);
    ImGui::PopStyleVar();
    return open;
}

} // namespace

void Ui::drawSettings() {
    const std::string id = std::string(tr(S::Settings)) + "###settings";
    if (settingsOpen_) {
        ImGui::OpenPopup(id.c_str());
        settingsOpen_ = false;
    }
    float fs = ImGui::GetFontSize();
    if (!beginDialog(id.c_str(), fs * 34.f)) return;
    Settings& st = app_.settings();

    ImGui::PushFont(fonts_.medium, 0.f);
    ImGui::TextUnformatted(tr(S::SetLanguage));
    ImGui::PopFont();
    ImGui::SetNextItemWidth(fs * 14.f);
    const std::string current = currentLanguage();
    const char* currentName = "English";
    for (const auto& l : languages()) {
        if (current == l.code) currentName = l.nativeName;
    }
    if (ImGui::BeginCombo("##language", currentName)) {
        for (const auto& l : languages()) {
            const bool chosen = current == l.code;
            if (ImGui::Selectable(l.nativeName, chosen)) {
                app_.setLanguageChoice(l.code);
                fontsDirty_ = true;
            }
            if (chosen) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::Dummy(ImVec2(0, fs * 0.4f));

    ImGui::PushFont(fonts_.medium, 0.f);
    ImGui::TextUnformatted(tr(S::SetOutput));
    ImGui::PopFont();
    dimText(st.outputDir.empty() ? trf(S::SetOutputDefault, tr(S::OutputFolderName)) : pathUtf8(st.outputDir));
    bool first = true;
    if (flowButton(kIconFolder, tr(S::ChooseFolder), fonts_.icon, kCard, kCardHover, kText, fs * 2.0f, first)) {
        auto r = showDialog(hwnd_, true, tr(S::DlgOutputFolder));
        if (!r.empty()) app_.setOutputDir(r.front());
    }
    if (!st.outputDir.empty() && flowButton(kIconRefresh, tr(S::NextToVideo), fonts_.icon, kCard, kCardHover, kText, fs * 2.0f, first)) {
        app_.setOutputDir({});
    }
    ImGui::Dummy(ImVec2(0, fs * 0.4f));

    ImGui::PushFont(fonts_.medium, 0.f);
    ImGui::TextUnformatted(tr(S::SetParallel));
    ImGui::PopFont();
    ImGui::SetNextItemWidth(fs * 14.f);
    ImGui::SliderInt("##par", &st.parallel, 1, 8);
    dimText(tr(S::SetParallelHint));
    ImGui::Dummy(ImVec2(0, fs * 0.4f));
    ImGui::Checkbox(tr(S::RememberSamples), &st.rememberSources);
    ImGui::Dummy(ImVec2(0, fs * 0.2f));
    dimText(tr(app_.ffmpegPath().empty() ? S::FfmpegMissing : S::FfmpegOk));
    ImGui::Dummy(ImVec2(0, fs * 0.3f));
    first = true;
    if (flowButton(kIconDelete, tr(S::ClearSamples), fonts_.icon, kCard, kCardHover, kText, fs * 2.0f, first)) app_.clearSources();
    if (flowButton(kIconDelete, tr(S::RemoveFinished), fonts_.icon, kCard, kCardHover, kText, fs * 2.0f, first)) app_.removeFinished();
    if (flowButton(kIconDelete, tr(S::ClearList), fonts_.icon, kCard, kCardHover, kText, fs * 2.0f, first)) app_.clearBroken();
    ImGui::Dummy(ImVec2(0, fs * 0.4f));
    if (iconButton(kIconCheck, tr(S::Done), fonts_.icon, kAccent, kAccentHover, IM_COL32_WHITE, ImVec2(0, fs * 2.1f))) {
        app_.saveSettings();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void Ui::drawUpdates() {
    const std::string id = std::string(tr(S::Updates)) + "###updates";
    if (updatesOpen_) {
        ImGui::OpenPopup(id.c_str());
        updatesOpen_ = false;
    }
    float fs = ImGui::GetFontSize();
    if (!beginDialog(id.c_str(), fs * 32.f)) return;

    const UpdateView v = app_.updateView();
    const bool busyRepairs = app_.activeRepairs() > 0 || app_.queuedRepairs() > 0;
    ImGui::TextUnformatted(trf(S::UpdCurrent, MR_VERSION_STRING).c_str());
    ImGui::Dummy(ImVec2(0, fs * 0.2f));

    switch (v.stage) {
        case UpdateStage::Idle:
            break;
        case UpdateStage::Checking:
            dimText(tr(S::UpdChecking));
            break;
        case UpdateStage::UpToDate:
            colorText(kGreen, tr(S::UpdUpToDate));
            break;
        case UpdateStage::Available:
            ImGui::PushFont(fonts_.medium, 0.f);
            colorText(kAccent, trf(S::UpdAvailable, v.release.version.c_str()));
            ImGui::PopFont();
            break;
        case UpdateStage::Downloading: {
            ImGui::TextUnformatted(trf(S::UpdDownloading, int(v.progress * 100)).c_str());
            ImGui::ProgressBar(v.progress, ImVec2(-1.f, fs * 0.5f), "");
            break;
        }
        case UpdateStage::Installing:
            dimText(tr(S::UpdInstalling));
            break;
        case UpdateStage::Installed:
            colorText(kGreen, trf(S::UpdReady, v.release.version.c_str()));
            break;
        case UpdateStage::Failed:
            colorText(kRed, v.error);
            break;
    }

    if ((v.stage == UpdateStage::Available || v.stage == UpdateStage::Installed) && !v.release.notes.empty()) {
        ImGui::Dummy(ImVec2(0, fs * 0.2f));
        ImGui::PushFont(fonts_.medium, 0.f);
        ImGui::TextUnformatted(tr(S::UpdWhatsNew));
        ImGui::PopFont();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, col(kCard));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(fs * 0.6f, fs * 0.5f));
        ImGui::BeginChild("notes", ImVec2(0, fs * 10.f), ImGuiChildFlags_AlwaysUseWindowPadding);
        dimText(v.release.notes);
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }
    if (v.stage == UpdateStage::Available && busyRepairs) colorText(kAmber, tr(S::UpdBusy));

    ImGui::Dummy(ImVec2(0, fs * 0.2f));
    bool first = true;
    const bool working = v.stage == UpdateStage::Checking || v.stage == UpdateStage::Downloading || v.stage == UpdateStage::Installing;
    if (v.stage == UpdateStage::Available || (v.stage == UpdateStage::Failed && !v.release.archiveUrl.empty())) {
        if (flowButton(kIconDownload, tr(S::UpdInstall), fonts_.icon, kAccent, kAccentHover, IM_COL32_WHITE, fs * 2.1f, first, busyRepairs)) app_.installUpdate();
    } else if (v.stage == UpdateStage::Installed) {
        if (flowButton(kIconRefresh, tr(S::UpdRestart), fonts_.icon, kAccent, kAccentHover, IM_COL32_WHITE, fs * 2.1f, first)) {
            if (app_.restartIntoUpdate()) PostMessageW(static_cast<HWND>(hwnd_), WM_CLOSE, 0, 0);
        }
    } else if (flowButton(kIconRefresh, tr(S::UpdCheck), fonts_.icon, kAccent, kAccentHover, IM_COL32_WHITE, fs * 2.1f, first, working)) {
        app_.checkForUpdates();
    }
    if (flowButton(kIconLink, tr(S::UpdOpenPage), fonts_.icon, kCard, kCardHover, kText, fs * 2.1f, first)) {
        openUrl(v.release.pageUrl.empty() ? fromUtf8(MR_REPO_URL "/releases/latest") : fromUtf8(v.release.pageUrl));
    }
    // Installing takes a moment and must finish, so only the network steps can be stopped.
    if (v.stage == UpdateStage::Checking || v.stage == UpdateStage::Downloading) {
        if (flowButton(kIconStop, tr(S::MenuCancel), fonts_.icon, kCard, kCardHover, kText, fs * 2.1f, first)) app_.cancelUpdate();
    }
    if (flowButton(kIconClose, tr(S::Close), fonts_.icon, kCard, kCardHover, kText, fs * 2.1f, first, working)) ImGui::CloseCurrentPopup();
    ImGui::Dummy(ImVec2(0, fs * 0.1f));
    dimText(tr(S::UpdPrivacy));
    ImGui::EndPopup();
}

void Ui::drawReport() {
    const std::string id = std::string(tr(S::ReportProblem)) + "###report";
    if (reportOpen_) {
        ImGui::OpenPopup(id.c_str());
        reportOpen_ = false;
    }
    float fs = ImGui::GetFontSize();
    if (!beginDialog(id.c_str(), fs * 38.f)) return;

    BrokenPtr selected;
    for (const auto& b : app_.broken()) {
        if (b->id == selectedId_) selected = b;
    }
    ReportInput input;
    input.description = reportText_;
    input.crashNote = crashNote_;
    input.includeDetails = reportDetails_;
    input.hideNames = reportHideNames_;

    dimText(tr(S::RepIntro));
    if (!crashNote_.empty()) colorText(kAmber, tr(S::RepCrash));
    ImGui::Dummy(ImVec2(0, fs * 0.1f));
    ImGui::PushFont(fonts_.medium, 0.f);
    ImGui::TextUnformatted(tr(S::RepWhat));
    ImGui::PopFont();
    ImGui::InputTextMultiline("##what", reportText_, sizeof reportText_, ImVec2(-1.f, fs * 4.f));
    ImGui::Checkbox(tr(S::RepInclude), &reportDetails_);
    if (reportDetails_) {
        ImGui::SameLine(0, fs);
        ImGui::Checkbox(tr(S::RepHide), &reportHideNames_);
        ImGui::PushFont(fonts_.medium, 0.f);
        ImGui::TextUnformatted(tr(S::RepPreview));
        ImGui::PopFont();
        // Hiding names is slow with thousands of samples, so the preview refreshes about once a second.
        const u64 previewKey = (selected ? selected->id * 2 : 0) + (reportHideNames_ ? 1 : 0);
        if (previewKey != reportPreviewKey_ || app_.now() >= reportPreviewUntil_) {
            reportPreview_ = buildDiagnostics(app_, selected.get(), input);
            reportPreviewKey_ = previewKey;
            reportPreviewUntil_ = app_.now() + 1.0;
        }
        const std::string& details = reportPreview_;
        ImGui::PushStyleColor(ImGuiCol_ChildBg, col(kCard));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(fs * 0.6f, fs * 0.5f));
        ImGui::BeginChild("preview", ImVec2(0, fs * 7.f), ImGuiChildFlags_AlwaysUseWindowPadding);
        dimText(details);
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }
    ImGui::Dummy(ImVec2(0, fs * 0.2f));

    auto report = [&] { return buildReport(app_, selected.get(), input); };
    bool first = true;
    if (flowButton(kIconLink, tr(S::RepOpen), fonts_.icon, kAccent, kAccentHover, IM_COL32_WHITE, fs * 2.1f, first)) {
        copyToClipboard(hwnd_, report());
        openUrl(issueUrl(app_, selected.get(), input));
        reportStatus_ = tr(S::RepCopied);
    }
    if (flowButton(kIconCopy, tr(S::RepCopy), fonts_.icon, kCard, kCardHover, kText, fs * 2.1f, first)) {
        copyToClipboard(hwnd_, report());
        reportStatus_ = tr(S::RepCopied);
    }
    if (flowButton(kIconSave, tr(S::RepSave), fonts_.icon, kCard, kCardHover, kText, fs * 2.1f, first)) {
        const fs::path file = saveDialog(hwnd_, tr(S::DlgSaveReport), L"MaxVideoRepair-report.txt");
        if (!file.empty()) {
            std::ofstream out(file, std::ios::binary);
            out << report();
            if (out) reportStatus_ = trf(S::RepSaved, pathUtf8(file).c_str());
        }
    }
    if (MR_SUPPORT_EMAIL[0] && flowButton(kIconMail, tr(S::RepEmail), fonts_.icon, kCard, kCardHover, kText, fs * 2.1f, first)) {
        copyToClipboard(hwnd_, report());
        openUrl(mailUrl(MR_SUPPORT_EMAIL, report()));
        reportStatus_ = tr(S::RepCopied);
    }
    if (flowButton(kIconClose, tr(S::Close), fonts_.icon, kCard, kCardHover, kText, fs * 2.1f, first)) {
        reportStatus_.clear();
        ImGui::CloseCurrentPopup();
    }
    if (!reportStatus_.empty()) colorText(kGreen, reportStatus_);
    ImGui::EndPopup();
}

void Ui::drawAbout() {
    const std::string id = std::string(tr(S::About)) + "###about";
    if (aboutOpen_) {
        ImGui::OpenPopup(id.c_str());
        aboutOpen_ = false;
    }
    float fs = ImGui::GetFontSize();
    if (!beginDialog(id.c_str(), fs * 30.f)) return;

    ImGui::PushFont(fonts_.title, 0.f);
    ImGui::TextUnformatted("Max Video Repair");
    ImGui::PopFont();
    dimText(trf(S::AboutVersion, MR_VERSION_STRING));
    ImGui::Dummy(ImVec2(0, fs * 0.1f));
    ImGui::PushTextWrapPos(0.f);
    ImGui::TextUnformatted(tr(S::AboutDesc));
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0, fs * 0.2f));
    ImGui::TextUnformatted(trf(S::AboutAuthor, MR_AUTHOR).c_str());
    dimText(MR_COPYRIGHT);
    dimText(tr(S::AboutLicense));
    ImGui::Dummy(ImVec2(0, fs * 0.2f));
    bool first = true;
    if (flowButton(kIconLink, tr(S::AboutSource), fonts_.icon, kCard, kCardHover, kText, fs * 2.1f, first)) openUrl(fromUtf8(MR_REPO_URL));
    if (flowButton(kIconInfo, tr(S::AboutLicenseBtn), fonts_.icon, kCard, kCardHover, kText, fs * 2.1f, first)) openDocument(L"LICENSE", "LICENSE");
    if (flowButton(kIconInfo, tr(S::AboutNotices), fonts_.icon, kCard, kCardHover, kText, fs * 2.1f, first)) openDocument(L"THIRD-PARTY-NOTICES.md", "THIRD-PARTY-NOTICES.md");
    ImGui::Dummy(ImVec2(0, fs * 0.2f));
    if (iconButton(kIconClose, tr(S::Close), fonts_.icon, kAccent, kAccentHover, IM_COL32_WHITE, ImVec2(0, fs * 2.1f))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void Ui::setCrashNote(const std::string& note) {
    crashNote_ = note;
    if (!crashNote_.empty()) reportOpen_ = true;
}

bool Ui::takeFontsDirty() {
    const bool dirty = fontsDirty_;
    fontsDirty_ = false;
    return dirty;
}

void Ui::draw() {
    app_.pump();
    updateThumbnail();

    // If nothing is selected, show the first video: that makes the details panel useful right away.
    if (selectedId_ == 0 && !app_.broken().empty()) selectedId_ = app_.broken().front()->id;

    if (autostart_ && app_.indexingCount() == 0 && !app_.broken().empty() && !app_.sources().empty()) {
        autostart_ = false;
        app_.startAll();
    }

#ifdef MR_TEST_HOOKS
    // Changes the language in a running program, the way the settings window does.
    if (!testLanguage_.empty() && ++testFrames_ == 10) {
        app_.setLanguageChoice(testLanguage_);
        fontsDirty_ = true;
    }
    // Presses the buttons of the update window by itself, for tests/update_test.py.
    if (autoUpdate_) {
        const UpdateStage stage = app_.updateView().stage;
        if (stage == UpdateStage::Idle) {
            updatesOpen_ = true;
            app_.checkForUpdates();
        } else if (stage == UpdateStage::Available) {
            app_.installUpdate();
        } else if (stage == UpdateStage::Installed) {
            autoUpdate_ = false;
            if (app_.restartIntoUpdate()) PostMessageW(static_cast<HWND>(hwnd_), WM_CLOSE, 0, 0);
        }
    }
#endif

    std::string t = app_.takeToast();
    if (!t.empty()) {
        toast_ = t;
        toastUntil_ = app_.now() + 4.0;
    }

    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);

    float fs = ImGui::GetFontSize();
    float margin = fs * 1.05f;
    ImVec2 origin = ImVec2(vp->WorkPos.x + margin, vp->WorkPos.y + fs * 0.25f);
    float w = vp->WorkSize.x - margin * 2.f;
    float h = vp->WorkSize.y - fs * 0.25f;

    ImGui::SetCursorScreenPos(origin);
    ImGui::BeginChild("hdr", ImVec2(w, fs * 3.2f), 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    drawHeader();
    ImGui::EndChild();

    float top = origin.y + fs * 3.3f;
    float bottomH = fs * 3.7f;
    float panelH = origin.y + h - top - bottomH;
    float gap = fs * 0.75f;
    float w1 = (w - gap * 2.f) * 0.37f;
    float w2 = (w - gap * 2.f) * 0.26f;
    float w3 = (w - gap * 2.f) - w1 - w2;

    ImGui::SetCursorScreenPos(ImVec2(origin.x, top));
    drawBrokenPanel(w1, panelH);
    ImGui::SetCursorScreenPos(ImVec2(origin.x + w1 + gap, top));
    drawSourcesPanel(w2, panelH);
    ImGui::SetCursorScreenPos(ImVec2(origin.x + w1 + gap + w2 + gap, top));
    drawDetailsPanel(w3, panelH);

    ImGui::SetCursorScreenPos(ImVec2(origin.x, top + panelH + fs * 0.4f));
    ImGui::BeginChild("bottom", ImVec2(w, fs * 3.1f), 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    drawBottomBar();
    ImGui::EndChild();

    // A short message at the bottom
    if (!toast_.empty() && app_.now() < toastUntil_) {
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        ImVec2 ts = fonts_.body->CalcTextSizeA(fs, FLT_MAX, fs * 34.f, toast_.c_str());
        float tw = ts.x + fs * 2.f, th = ts.y + fs * 1.1f;
        ImVec2 tp(vp->WorkPos.x + (vp->WorkSize.x - tw) * 0.5f, vp->WorkPos.y + vp->WorkSize.y - th - fs * 4.6f);
        fg->AddRectFilled(tp, ImVec2(tp.x + tw, tp.y + th), IM_COL32(38, 44, 66, 250), fs * 0.6f);
        fg->AddRect(tp, ImVec2(tp.x + tw, tp.y + th), kAccent, fs * 0.6f);
        fg->AddText(fonts_.body, fs, ImVec2(tp.x + fs, tp.y + fs * 0.55f), kText, toast_.c_str(), nullptr, fs * 34.f);
    }

    drawSettings();
    drawUpdates();
    drawReport();
    drawAbout();
    ImGui::End();
}

} // namespace app
