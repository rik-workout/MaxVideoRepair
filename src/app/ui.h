// The program's interface (Dear ImGui).
#pragma once
#include <string>
#include <vector>

#include "app_state.h"

struct ImFont;
struct ID3D11Device;
struct ID3D11ShaderResourceView;

namespace app {

struct UiFonts {
    ImFont* body = nullptr;
    ImFont* medium = nullptr;
    ImFont* title = nullptr;
    ImFont* icon = nullptr;
};

class Ui {
public:
    Ui(App& app, ID3D11Device* device, void* hwnd);
    ~Ui();
    void applyTheme(float dpiScale);
    void loadFonts(float dpiScale);
    void draw();
    // Files were dropped into the window. x, y: the drop point in the client area.
    void onDrop(const std::vector<fs::path>& paths, float x, float y);
    void setAutostart() { autostart_ = true; }
    void setAutoUpdate() { autoUpdate_ = true; }
    void setTestLanguageSwitch(const std::string& code) { testLanguage_ = code; }
    // For automated interface checks: opens a dialog by name.
    void openTestDialog(const std::string& name);
    // Offers a problem report about the previous run.
    void setCrashNote(const std::string& note);
    // True once after a language change: the font order depends on the language.
    bool takeFontsDirty();

private:
    void drawHeader();
    void drawBrokenPanel(float w, float h);
    void drawSourcesPanel(float w, float h);
    void drawDetailsPanel(float w, float h);
    void drawBottomBar();
    void drawSettings();
    void drawUpdates();
    void drawReport();
    void drawAbout();
    void drawBrokenRow(const BrokenPtr& item, float width);
    void drawDropHint(const char* icon, const char* title, const char* hint);
    void updateThumbnail();
    void pickFiles(Intent intent);
    void pickFolder(Intent intent);

    App& app_;
    ID3D11Device* device_;
    void* hwnd_;
    UiFonts fonts_;
    float dpi_ = 1.f;

    u64 selectedId_ = 0;
    bool settingsOpen_ = false;
    bool updatesOpen_ = false;
    bool reportOpen_ = false;
    bool aboutOpen_ = false;
    bool autostart_ = false;
    bool autoUpdate_ = false;
    std::string testLanguage_;
    [[maybe_unused]] int testFrames_ = 0;
    bool fontsDirty_ = false;
    float brokenX0_ = 0, brokenX1_ = 0, sourcesX0_ = 0, sourcesX1_ = 0;

    ID3D11ShaderResourceView* thumbSrv_ = nullptr;
    fs::path thumbPath_;
    fs::path thumbWanted_;
    int thumbW_ = 0, thumbH_ = 0;

    std::string toast_;
    double toastUntil_ = 0;

    char reportText_[4096] = {};
    bool reportDetails_ = true;
    bool reportHideNames_ = true;
    std::string reportStatus_;
    std::string reportPreview_;
    u64 reportPreviewKey_ = ~u64(0);
    double reportPreviewUntil_ = 0.0;
    std::string crashNote_;
};

} // namespace app
