// Entry point: the Windows window, Direct3D 11 and the drawing loop.
#include <d3d11.h>
#include <shellapi.h>
#include <windows.h>
#include <windowsx.h>

#include "app_state.h"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "report.h"
#include "ui.h"

#ifdef MR_TEST_HOOKS
#include <filesystem>
#include <fstream>
#include <set>

#include "imgui_internal.h"
#endif

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {

ID3D11Device* gDevice = nullptr;
ID3D11DeviceContext* gContext = nullptr;
IDXGISwapChain* gSwap = nullptr;
ID3D11RenderTargetView* gRtv = nullptr;
UINT gResizeW = 0, gResizeH = 0;
app::Ui* gUi = nullptr;
bool gWake = true;

void createRtv() {
    ID3D11Texture2D* back = nullptr;
    gSwap->GetBuffer(0, IID_PPV_ARGS(&back));
    if (back) {
        gDevice->CreateRenderTargetView(back, nullptr, &gRtv);
        back->Release();
    }
}

void destroyRtv() {
    if (gRtv) {
        gRtv->Release();
        gRtv = nullptr;
    }
}

bool startGraphics(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got{};
    // Loaded by hand and only after the search is limited to the system folder: as an ordinary dependency, d3d11.dll
    // would bring in dxgi.dll before the program starts, and a planted dxgi.dll next to the program would be picked up.
    const HMODULE d3d11 = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto createDevice = d3d11 ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(reinterpret_cast<void*>(GetProcAddress(d3d11, "D3D11CreateDeviceAndSwapChain"))) : nullptr;
    if (!createDevice) return false;
    HRESULT hr = createDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &gSwap, &gDevice, &got, &gContext);
    if (FAILED(hr)) {  // no graphics card, remote desktop, a broken driver: drawing works without them, only slower
        hr = createDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &gSwap, &gDevice, &got, &gContext);
    }
    if (FAILED(hr)) return false;
    createRtv();
    return true;
}

void destroyDevice() {
    destroyRtv();
    if (gSwap) gSwap->Release();
    if (gContext) gContext->Release();
    if (gDevice) gDevice->Release();
}

#ifdef MR_TEST_HOOKS
// Moves a virtual mouse over the whole window, pressing nothing, and writes down every ID that two
// items share. Dear ImGui only notices such a pair while the pointer is on it.
class IdSweep {
public:
    explicit IdSweep(std::wstring path) : path_(std::move(path)) {}
    bool enabled() const { return !path_.empty(); }
    void beforeFrame() { ImGui::GetIO().AddMousePosEvent(x_, y_); }
    // Returns true when the whole window has been covered and the report is written.
    bool afterDraw() {
        const ImGuiContext& g = *ImGui::GetCurrentContext();
        if (g.HoveredIdPreviousFrameItemCount > 1 && ids_.insert(g.HoveredIdPreviousFrame).second) {
            found_ += "conflict near " + std::to_string(int(x_)) + "," + std::to_string(int(y_)) + "\n";
        }
        ++points_;
        const ImVec2 size = ImGui::GetIO().DisplaySize;
        const float step = ImGui::GetFontSize() * 0.6f;
        x_ += step;
        if (x_ < size.x) return false;
        x_ = 0.f;
        y_ += step;
        if (y_ < size.y) return false;
        std::ofstream(std::filesystem::path(path_)) << found_ << "points=" << points_ << " conflicts=" << ids_.size() << "\n";
        return true;
    }

private:
    std::wstring path_;
    std::string found_;
    std::set<ImGuiID> ids_;
    int points_ = 0;
    float x_ = 0.f, y_ = 0.f;
};

// Saves the finished frame as a BMP. Screen capture functions do not see Direct3D windows reliably.
void saveFrame(const std::wstring& path) {
    ID3D11Texture2D* back = nullptr;
    gSwap->GetBuffer(0, IID_PPV_ARGS(&back));
    if (!back) return;
    D3D11_TEXTURE2D_DESC desc{};
    back->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ID3D11Texture2D* copy = nullptr;
    gDevice->CreateTexture2D(&desc, nullptr, &copy);
    if (copy) {
        gContext->CopyResource(copy, back);
        D3D11_MAPPED_SUBRESOURCE map{};
        if (SUCCEEDED(gContext->Map(copy, 0, D3D11_MAP_READ, 0, &map))) {
            const DWORD w = desc.Width, h = desc.Height;
            std::vector<unsigned char> pixels(size_t(w) * h * 4);
            for (DWORD y = 0; y < h; ++y) {
                const auto* from = static_cast<const unsigned char*>(map.pData) + size_t(map.RowPitch) * y;
                unsigned char* to = pixels.data() + size_t(w) * 4 * y;
                for (DWORD x = 0; x < w; ++x) {
                    to[x * 4] = from[x * 4 + 2];
                    to[x * 4 + 1] = from[x * 4 + 1];
                    to[x * 4 + 2] = from[x * 4];
                    to[x * 4 + 3] = 255;
                }
            }
            gContext->Unmap(copy, 0);
            BITMAPINFOHEADER info{};
            info.biSize = sizeof info;
            info.biWidth = LONG(w);
            info.biHeight = -LONG(h);
            info.biPlanes = 1;
            info.biBitCount = 32;
            info.biCompression = BI_RGB;
            BITMAPFILEHEADER head{};
            head.bfType = 0x4D42;
            head.bfOffBits = sizeof head + sizeof info;
            head.bfSize = head.bfOffBits + DWORD(pixels.size());
            HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f != INVALID_HANDLE_VALUE) {
                DWORD done = 0;
                WriteFile(f, &head, sizeof head, &done, nullptr);
                WriteFile(f, &info, sizeof info, &done, nullptr);
                WriteFile(f, pixels.data(), DWORD(pixels.size()), &done, nullptr);
                CloseHandle(f);
            }
        }
        copy->Release();
    }
    back->Release();
}
#endif

LRESULT WINAPI wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    gWake = true;
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return 1;
    switch (msg) {
        case WM_SIZE:
            if (wp != SIZE_MINIMIZED) {
                gResizeW = LOWORD(lp);
                gResizeH = HIWORD(lp);
            }
            return 0;
        case WM_DPICHANGED: {
            // The window moved to a monitor with another scale: the interface follows it.
            const auto* rc = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(hwnd, nullptr, rc->left, rc->top, rc->right - rc->left, rc->bottom - rc->top, SWP_NOZORDER | SWP_NOACTIVATE);
            if (gUi) gUi->applyTheme(float(HIWORD(wp)) / 96.f);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
            UINT dpi = GetDpiForWindow(hwnd);
            mm->ptMinTrackSize.x = MulDiv(980, int(dpi), 96);
            mm->ptMinTrackSize.y = MulDiv(600, int(dpi), 96);
            return 0;
        }
        case WM_DROPFILES: {
            HDROP drop = reinterpret_cast<HDROP>(wp);
            POINT pt{};
            DragQueryPoint(drop, &pt);
            UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            std::vector<mr::fs::path> paths;
            for (UINT i = 0; i < n; ++i) {
                UINT len = DragQueryFileW(drop, i, nullptr, 0);
                std::wstring s(len + 1, L'\0');
                DragQueryFileW(drop, i, s.data(), len + 1);
                s.resize(len);
                paths.emplace_back(s);
            }
            DragFinish(drop);
            if (gUi) gUi->onDrop(paths, float(pt.x), float(pt.y));
            return 0;
        }
        case WM_SYSCOMMAND:
            if ((wp & 0xFFF0) == SC_KEYMENU) return 0;
            break;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int) {
    // A portable program often sits in a downloads folder: libraries are loaded only from the system folder.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ImGui_ImplWin32_EnableDpiAwareness();
    app::installCrashHandler(app::settingsDir());
    app::initLanguage();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"MaxVideoRepairWindow";
    RegisterClassExW(&wc);

    POINT origin{100, 80};
    HMONITOR mon = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    float dpi = ImGui_ImplWin32_GetDpiScaleForMonitor(mon);
    int w = int(1360 * dpi), h = int(840 * dpi);
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(mon, &mi);
    int sw = mi.rcWork.right - mi.rcWork.left, sh = mi.rcWork.bottom - mi.rcWork.top;
    w = std::min(w, sw);
    h = std::min(h, sh);
    int x = mi.rcWork.left + (sw - w) / 2, y = mi.rcWork.top + (sh - h) / 2;

    HWND hwnd = CreateWindowExW(WS_EX_ACCEPTFILES, wc.lpszClassName, L"Max Video Repair", WS_OVERLAPPEDWINDOW, x, y, w, h, nullptr, nullptr, inst, nullptr);
    if (!startGraphics(hwnd)) {
        MessageBoxW(hwnd, mr::fromUtf8(mr::tr(mr::S::ErrGraphics)).c_str(), L"Max Video Repair", MB_ICONERROR);
        destroyDevice();
        return 1;
    }

    // A dark window frame, so that the title bar matches the interface (DWMWA_USE_IMMERSIVE_DARK_MODE)
    BOOL dark = TRUE;
    using DwmSet = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
        auto setAttr = reinterpret_cast<DwmSet>(reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")));
        if (setAttr) setAttr(hwnd, 20, &dark, sizeof dark);
    }

    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
#if defined(NDEBUG) && !defined(MR_TEST_HOOKS)
    // This red window is meant for developers and must never reach the people using the program.
    io.ConfigDebugHighlightIdConflicts = false;
#endif
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(gDevice, gContext);

    {
        app::App state;
        app::Ui ui(state, gDevice, hwnd);
        ui.applyTheme(dpi);
        ui.loadFonts(dpi);
        gUi = &ui;
        ui.setCrashNote(app::takeCrashNote(app::settingsDir()));

#ifdef MR_TEST_HOOKS
        std::wstring shotPath, sweepPath;
#endif
        // Start with a ready list: files dropped onto the program's icon
        if (cmdLine && cmdLine[0]) {
            int argc = 0;
            LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
            std::vector<mr::fs::path> paths;
            for (int i = 1; i < argc; ++i) {
                const std::wstring arg = argv[i];
                if (arg.rfind(L"--lang=", 0) == 0) {
                    mr::setLanguage(mr::toUtf8(arg.substr(7)));
                    continue;
                }
#ifdef MR_TEST_HOOKS
                // Keys for automated checks of the interface. Release builds do not have them.
                if (arg == L"--test-autostart") {
                    ui.setAutostart();
                    continue;
                }
                if (arg.rfind(L"--test-dialog=", 0) == 0) {
                    ui.openTestDialog(mr::toUtf8(arg.substr(14)));
                    continue;
                }
                if (arg.rfind(L"--test-switch-lang=", 0) == 0) {
                    ui.setTestLanguageSwitch(mr::toUtf8(arg.substr(19)));
                    continue;
                }
                if (arg == L"--test-update") {
                    ui.setAutoUpdate();
                    continue;
                }
                if (arg.rfind(L"--test-shot=", 0) == 0) {
                    shotPath = arg.substr(12);
                    continue;
                }
                if (arg.rfind(L"--test-id-sweep=", 0) == 0) {
                    sweepPath = arg.substr(16);
                    continue;
                }
                if (arg.rfind(L"--test-size=", 0) == 0) {
                    int sizeW = 0, sizeH = 0;
                    if (swscanf(arg.c_str() + 12, L"%dx%d", &sizeW, &sizeH) == 2) {
                        const int scale = int(GetDpiForWindow(hwnd));
                        SetWindowPos(hwnd, nullptr, 0, 0, MulDiv(sizeW, scale, 96), MulDiv(sizeH, scale, 96), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                    }
                    continue;
                }
                if (arg == L"--test-crash") *static_cast<volatile int*>(nullptr) = 1;
#endif
                paths.emplace_back(arg);
            }
            LocalFree(argv);
            if (!paths.empty()) state.addPaths(paths, app::Intent::Auto);
        }

        const float clear[4] = {14 / 255.f, 16 / 255.f, 22 / 255.f, 1.f};
        bool running = true;
        int idleFrames = 0;
#ifdef MR_TEST_HOOKS
        IdSweep sweep(sweepPath);
        const DWORD sweepFrom = GetTickCount() + 1500;
#endif
        while (running) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                if (msg.message == WM_QUIT) running = false;
            }
            if (!running) break;

            // No processor use when idle: redrawing only on events or during work.
            const app::UpdateStage updateStage = state.updateView().stage;
            const bool updating = updateStage == app::UpdateStage::Checking || updateStage == app::UpdateStage::Downloading || updateStage == app::UpdateStage::Installing;
            bool busy = state.activeRepairs() > 0 || state.indexingCount() > 0 || updating;
            if (gWake || busy) idleFrames = 0;
            else ++idleFrames;
            gWake = false;
            if (idleFrames > 3) {
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 120, QS_ALLINPUT);
            } else if (IsIconic(hwnd)) {
                Sleep(50);
                continue;
            }

            if (gResizeW != 0 && gResizeH != 0) {
                destroyRtv();
                gSwap->ResizeBuffers(0, gResizeW, gResizeH, DXGI_FORMAT_UNKNOWN, 0);
                gResizeW = gResizeH = 0;
                createRtv();
            }

            if (ui.takeFontsDirty()) ui.loadFonts(GetDpiForWindow(hwnd) / 96.f);

            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            UINT swapInterval = 1;
#ifdef MR_TEST_HOOKS
            // The virtual mouse waits until the lists are filled, then runs at full speed.
            const bool sweeping = sweep.enabled() && state.indexingCount() == 0 && GetTickCount() > sweepFrom;
            if (sweeping) {
                sweep.beforeFrame();
                swapInterval = 0;
                gWake = true;
            }
#endif
            ImGui::NewFrame();
            ui.draw();
#ifdef MR_TEST_HOOKS
            if (sweeping && sweep.afterDraw()) running = false;
#endif
            ImGui::Render();
            gContext->OMSetRenderTargets(1, &gRtv, nullptr);
            gContext->ClearRenderTargetView(gRtv, clear);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
#ifdef MR_TEST_HOOKS
            // The picture is taken once the lists are filled and the dialogs have settled.
            static DWORD shotFrom = GetTickCount() + 1500;
            if (state.activeRepairs() > 0 || state.queuedRepairs() > 0) shotFrom = GetTickCount() + 2500;
            if (!shotPath.empty() && state.indexingCount() == 0 && GetTickCount() > shotFrom) {
                saveFrame(shotPath);
                running = false;
            }
#endif
            gSwap->Present(swapInterval, 0);
        }
        gUi = nullptr;
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    destroyDevice();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    CoUninitialize();
    return 0;
}
