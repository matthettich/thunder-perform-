// The Windows app: a plain Win32 window with a Direct3D 11 swap chain, Dear ImGui drawn into it, and the shared
// host (engine + WASAPI audio) in the same process. There is no web view and no page: the UI is app/ui/ui.cpp,
// compiled into every shell.
//
//   ThunderPerform.exe [--selftest [--seconds N] [--report FILE]] [--null-audio] [--set FILE.tpset]
//
// `--selftest` is the phase 0 gate without a window: the engine's test tone through the host's audio path, then the
// silence after it, written as JSON. CI runs it (with the null output: a runner has no sound card). `--null-audio`
// without `--selftest` opens the window with the null output, for a machine with no sound card. `--set` opens a
// .tpset instead of the starter set; its folder is what the set's stored audio paths are relative to.
//
// The shell also owns the native file dialogs (Ui::setFileChooser): GetOpenFileNameW/GetSaveFileNameW, owned by the
// window's HWND (decision 28). The UI cannot open one itself, and the Windows one must be given a window to be modal.
#include <windows.h>

#include <commdlg.h>
#include <d3d11.h>

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include "host.h"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "midi_in.h"
#include "ui.h"

#ifndef TP_ENGINE_PIN
#define TP_ENGINE_PIN "unknown"
#endif
#ifndef TP_APP_PLATFORM
#define TP_APP_PLATFORM "unknown"
#endif

// The Win32 backend's message handler, declared at global scope exactly as imgui_impl_win32.cpp defines it (a
// declaration inside an anonymous namespace would be a different function and would not link).
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {

ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
IDXGISwapChain* g_swapChain = nullptr;
ID3D11RenderTargetView* g_target = nullptr;
bool g_swapChainOccluded = false;
UINT g_resizeWidth = 0, g_resizeHeight = 0;
tp::ui::Ui* g_ui = nullptr;   // for the window's messages: closing and shutting down (decision 67)

std::string toUtf8(const wchar_t* s) {
  if (!s || !*s) return std::string();
  const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
  if (n <= 1) return std::string();
  std::string out((size_t)n - 1, '\0');
  WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n, nullptr, nullptr);
  return out;
}

std::wstring gSetPath;   // --set FILE.tpset: the set to open in the window

std::wstring toWide(const std::string& s) {
  if (s.empty()) return std::wstring();
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
  if (n <= 1) return std::wstring();
  std::wstring out((size_t)n - 1, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
  return out;
}

// The folder for the app's own files, made if it is not there. "" when Windows names no application data folder.
std::string profileFolder() {
  wchar_t base[1024] = L"";
  const DWORD n = GetEnvironmentVariableW(L"APPDATA", base, 1024);
  if (n == 0 || n >= 1024) return std::string();
  const std::wstring folder = std::wstring(base) + L"\\Thunder Perform";
  CreateDirectoryW(folder.c_str(), nullptr);
  return toUtf8(folder.c_str());
}

// The General MIDI font, which the build puts beside the program. "" when Windows will not say where the program is.
std::string gmFontPath() {
  wchar_t exe[1024] = L"";
  const DWORD n = GetModuleFileNameW(nullptr, exe, 1024);
  if (n == 0 || n >= 1024) return std::string();
  const std::string path = toUtf8(exe);
  return path.substr(0, path.find_last_of('\\') + 1) + "FluidR3Mono_GM.sf3";
}

// The shell's file dialog (tp::ui::FileChooser). A cancel is `false` with no error; a dialog that failed says so, because
// it is not the same thing as a person changing their mind. `user` is the window the dialog is modal to.
bool chooseFile(void* user, const tp::ui::FileRequest& request, std::string* path, std::string* error) {
  const bool save = request.purpose == tp::ui::FilePurpose::SaveSet;
  // A set, opened or saved, is a .tpset; the import takes an audio file (decision 31).
  const bool set = request.purpose != tp::ui::FilePurpose::OpenAudio;
  wchar_t file[1024] = L"";
  if (save) {
    const std::wstring suggested = toWide(request.suggested);
    size_t i = 0;
    for (; i < suggested.size() && i + 1 < 1024; i++) file[i] = suggested[i];
    file[i] = L'\0';
  }
  const std::wstring title = toWide(request.title);
  const std::wstring folder = toWide(request.folder);

  OPENFILENAMEW ofn = {};
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = (HWND)user;
  ofn.lpstrFilter = set ? L"Thunder Perform sets (*.tpset)\0*.tpset\0All files\0*.*\0"
                        : L"Sounds and Thunder Plus songs\0*.wav;*.aif;*.aiff;*.aifc;*.flac;*.mp3;*.ogg;*.oga;*.thunder;*.json\0All files\0*.*\0";
  ofn.lpstrFile = file;
  ofn.nMaxFile = (DWORD)(sizeof(file) / sizeof(file[0]));
  ofn.lpstrTitle = title.empty() ? nullptr : title.c_str();
  ofn.lpstrInitialDir = folder.empty() ? nullptr : folder.c_str();
  ofn.lpstrDefExt = set ? L"tpset" : L"wav";
  // NOCHANGEDIR: the app's paths are relative to where it was started, so a dialog must not move the process there.
  ofn.Flags = save ? (OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR)
                   : (OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR);

  const BOOL ok = save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
  if (!ok) {
    const DWORD why = CommDlgExtendedError();
    if (why != 0 && error) {
      *error = "the file dialog failed (" + std::to_string((unsigned long)why) + ")";
    }
    return false;
  }
  if (path) *path = toUtf8(file);
  return true;
}

// Returns the process exit code when the command line asked for a headless run, -1 to open the window.
// `--null-audio` sets *nullAudio for either kind of run: a windowless one always uses the null output, and a windowed
// one uses it when asked, which is what showing the UI on a machine with no sound card needs (review finding #12 noted
// the flag used to be accepted and ignored here).
int runHeadless(int argc, wchar_t** argv, bool* nullAudio) {
  bool selftest = false;
  double seconds = 1.0;
  std::string report;
  for (int i = 1; i < argc; i++) {
    const std::wstring a = argv[i];
    if (a == L"--selftest") {
      selftest = true;
    } else if (a == L"--null-audio") {
      *nullAudio = true;
    } else if (a == L"--seconds" && i + 1 < argc) {
      seconds = _wtof(argv[++i]);
    } else if (a == L"--report" && i + 1 < argc) {
      report = toUtf8(argv[++i]);
    } else if (a == L"--set" && i + 1 < argc) {
      gSetPath = argv[++i];
    }
  }
  if (!selftest) return -1;
  return tp::runSelfTest(seconds, report);
}

// ---- Direct3D 11 -----------------------------------------------------------------------------------------------

bool createDevice(HWND hwnd) {
  DXGI_SWAP_CHAIN_DESC sd{};
  sd.BufferCount = 2;
  sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  sd.BufferDesc.RefreshRate.Numerator = 60;
  sd.BufferDesc.RefreshRate.Denominator = 1;
  // No DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH: it exists for exclusive-fullscreen mode changes, and a windowed app that
  // sets it only loses some of the fullscreen-optimisation paths (review finding #12).
  sd.Flags = 0;
  sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  sd.OutputWindow = hwnd;
  sd.SampleDesc.Count = 1;
  sd.Windowed = TRUE;
  sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

  const D3D_FEATURE_LEVEL levels[2] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
  D3D_FEATURE_LEVEL got;
  HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2,
                                             D3D11_SDK_VERSION, &sd, &g_swapChain, &g_device, &got, &g_context);
  if (hr == DXGI_ERROR_UNSUPPORTED) {   // no GPU driver: the WARP software rasteriser still draws the app
    hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd,
                                       &g_swapChain, &g_device, &got, &g_context);
  }
  if (FAILED(hr)) return false;

  ID3D11Texture2D* back = nullptr;
  hr = g_swapChain->GetBuffer(0, IID_PPV_ARGS(&back));
  if (FAILED(hr) || !back) return false;
  hr = g_device->CreateRenderTargetView(back, nullptr, &g_target);
  back->Release();
  return SUCCEEDED(hr) && g_target != nullptr;
}

void destroyDevice() {
  if (g_target) { g_target->Release(); g_target = nullptr; }
  if (g_swapChain) { g_swapChain->Release(); g_swapChain = nullptr; }
  if (g_context) { g_context->Release(); g_context = nullptr; }
  if (g_device) { g_device->Release(); g_device = nullptr; }
}

LRESULT WINAPI wndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
  if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wparam, lparam)) return true;
  switch (msg) {
    case WM_SIZE:
      if (wparam != SIZE_MINIMIZED) {
        g_resizeWidth = LOWORD(lparam);
        g_resizeHeight = HIWORD(lparam);
      }
      return 0;
    case WM_SYSCOMMAND:
      if ((wparam & 0xfff0) == SC_KEYMENU) return 0;   // no ALT menu
      break;
    case WM_CLOSE:
      // Work that is not saved: the window asks first, and closes later (Ui::quitting). Kept at once: whoever closes may
      // not wait for the answer.
      if (g_ui) g_ui->autosaveNow();
      if (g_ui && !g_ui->askQuit()) {
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
        return 0;
      }
      break;
    case WM_QUERYENDSESSION:   // Windows is shutting down: nothing holds it up, and the autosave keeps the work
      if (g_ui) g_ui->autosaveNow();
      return TRUE;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  bool nullAudio = false;
  const int headless = runHeadless(argc, argv, &nullAudio);
  if (headless >= 0) {
    LocalFree(argv);
    return headless;
  }

  ImGui_ImplWin32_EnableDpiAwareness();

  WNDCLASSEXW wc = {sizeof(wc), CS_CLASSDC, wndProc, 0, 0, instance, LoadIconW(instance, MAKEINTRESOURCEW(1)), nullptr, nullptr, nullptr,
                    L"ThunderPerform", nullptr};
  RegisterClassExW(&wc);
  RECT area = {0, 0, 1280, 800};
  AdjustWindowRect(&area, WS_OVERLAPPEDWINDOW, FALSE);
  HWND hwnd = CreateWindowW(wc.lpszClassName, L"Thunder Perform", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                            area.right - area.left, area.bottom - area.top, nullptr, nullptr, instance, nullptr);
  if (!hwnd || !createDevice(hwnd)) {
    destroyDevice();
    if (hwnd) DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, instance);
    return 1;
  }
  ShowWindow(hwnd, SW_SHOWDEFAULT);
  UpdateWindow(hwnd);

  tp::HostOptions options;
  options.platform = TP_APP_PLATFORM;
  options.enginePin = TP_ENGINE_PIN;
  options.nullAudio = nullAudio;
  tp::HostCore host(options);

  tp::ui::Display display;
  display.d = ImGui_ImplWin32_GetDpiScaleForHwnd(hwnd);
  display.unitsArePixels = true;
  display.platform = TP_APP_PLATFORM;
  display.touch = false;
  tp::ui::init(display);

  ImGui_ImplWin32_Init(hwnd);
  ImGui_ImplDX11_Init(g_device, g_context);

  tp::ui::Ui ui(host);
  ui.setFileChooser(&chooseFile, hwnd);
  ui.setGmFont(tp::fontFileReader(gmFontPath()));
  const std::string profile = profileFolder();
  ui.setProfileFolder(profile);
  if (!profile.empty()) ui.setAutosave(profile + "/autosave.tpset", 30.0);
  std::unique_ptr<tp::midi::Input> midi = tp::midi::openInput();
  ui.setMidiInput(midi.get());
  if (!gSetPath.empty()) {
    std::string why;
    if (!ui.loadSet(toUtf8(gSetPath.c_str()), &why)) {
      std::fprintf(stderr, "Thunder Perform: could not open the set: %s\n", why.c_str());
    }
  } else {
    std::string why;
    if (!ui.restoreAutosave(&why) && !why.empty()) std::fprintf(stderr, "Thunder Perform: could not restore the autosave: %s\n", why.c_str());
  }
  g_ui = &ui;
  ui.start();

  const float clear[4] = {tp::ui::kBackground[0], tp::ui::kBackground[1], tp::ui::kBackground[2], 1.0f};
  bool done = false, closing = false;
  while (!done) {
    MSG msg;
    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessage(&msg);
      if (msg.message == WM_QUIT) done = true;
    }
    if (done) break;
    if (ui.quitting() && !closing) {   // the person answered the question
      closing = true;
      PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }

    if (g_swapChainOccluded && g_swapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) {
      ui.pump();   // nothing is drawn, but controllers still play
      Sleep(10);
      continue;
    }
    g_swapChainOccluded = false;

    if (g_resizeWidth && g_resizeHeight) {
      if (g_target) { g_target->Release(); g_target = nullptr; }
      g_swapChain->ResizeBuffers(0, g_resizeWidth, g_resizeHeight, DXGI_FORMAT_UNKNOWN, 0);
      g_resizeWidth = g_resizeHeight = 0;
      ID3D11Texture2D* back = nullptr;
      g_swapChain->GetBuffer(0, IID_PPV_ARGS(&back));
      if (back) {
        g_device->CreateRenderTargetView(back, nullptr, &g_target);
        back->Release();
      }
    }

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    ui.frame();
    ImGui::Render();

    // A resize whose GetBuffer/CreateRenderTargetView failed leaves no target: drawing into null would crash, and the
    // next WM_SIZE that does produce one clears this and draws again (review finding #12).
    if (g_target) {
      g_context->OMSetRenderTargets(1, &g_target, nullptr);
      g_context->ClearRenderTargetView(g_target, clear);
      ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }
    g_swapChainOccluded = g_swapChain->Present(1, 0) == DXGI_STATUS_OCCLUDED;
  }

  g_ui = nullptr;
  ui.setMidiInput(nullptr);
  midi.reset();
  host.stop();
  ImGui_ImplDX11_Shutdown();
  ImGui_ImplWin32_Shutdown();
  tp::ui::shutdown();
  destroyDevice();
  DestroyWindow(hwnd);
  UnregisterClassW(wc.lpszClassName, instance);
  LocalFree(argv);
  return 0;
}
