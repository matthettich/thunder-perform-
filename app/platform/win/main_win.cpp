// The Windows shell: one Win32 window with a WebView2 control showing the app's page, and the shared host
// (tp::HostCore) behind it. The host owns the engine and miniaudio's WASAPI output; this file only moves messages
// between the page and the host. Nothing about the app's features lives here (docs/ARCHITECTURE.md).
//
// The page is served from the bundled web\ folder through WebView2's virtual host mapping
// (https://thunderperform.local/), so the page has a normal secure origin and no custom scheme code is needed.
// Options: --selftest [--report FILE] (the engine's test tone, headless, exit 0/1), --null-audio, --web DIR.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl.h>

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include "WebView2.h"
#include "WebView2EnvironmentOptions.h"
#include "host.h"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;

namespace {

constexpr UINT WM_TP_TICK = WM_APP + 1;
constexpr UINT_PTR TIMER_TICK = 1;
constexpr wchar_t kClassName[] = L"ThunderPerformWindow";
constexpr wchar_t kHost[] = L"thunderperform.local";
constexpr wchar_t kPageUrl[] = L"https://thunderperform.local/index.html";

HWND g_hwnd = nullptr;
ComPtr<ICoreWebView2Environment> g_env;
ComPtr<ICoreWebView2Controller> g_ctrl;
ComPtr<ICoreWebView2> g_web;
std::unique_ptr<tp::HostCore> g_host;

std::string W2U(const std::wstring& w) {
  if (w.empty()) return std::string();
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
  std::string s((size_t)n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
  return s;
}
std::wstring U2W(const std::string& s) {
  if (s.empty()) return std::wstring();
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring w((size_t)n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
  return w;
}

void writeFile(const std::string& path, const std::string& text) {
  FILE* f = _wfopen(U2W(path).c_str(), L"wb");
  if (f) {
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
  }
}

// --selftest: no window, no WebView2: the engine's tone through the host's audio path, the verdict in the report
// file (a GUI-subsystem exe has no console on a CI runner) and in the exit code.
[[noreturn]] void runSelfTest(const std::string& report) {
  const tp::HostCore::ToneResult r = tp::HostCore::selfTest(1.0);
  char b[512];
  std::snprintf(b, sizeof b, "{\"ok\":%s,\"rms\":%.6f,\"peak\":%.6f,\"silenceRms\":%.9f,\"frames\":%lld,\"sr\":%d,\"error\":\"%s\"}",
                r.ok ? "true" : "false", r.rms, r.peak, r.silenceRms, (long long)r.frames, r.sampleRate, r.error.c_str());
  const std::string text = std::string("SELFTEST ") + (r.ok ? "PASS" : "FAIL") + "\n" + b + "\n";
  if (!report.empty()) writeFile(report, text);
  if (AttachConsole(ATTACH_PARENT_PROCESS)) {
    FILE* out = nullptr;
    freopen_s(&out, "CONOUT$", "w", stdout);
    std::fputs(text.c_str(), stdout);
    std::fflush(stdout);
  }
  ExitProcess(r.ok ? 0 : 1);
}

void resizeWeb() {
  if (!g_ctrl || !g_hwnd) return;
  RECT r;
  GetClientRect(g_hwnd, &r);
  g_ctrl->put_Bounds(r);
}

// Host -> page: one message per line (the page listens on chrome.webview's "message").
void pumpHost() {
  if (!g_host || !g_web) return;
  std::string text = g_host->drain();
  while (!text.empty()) {
    const size_t nl = text.find('\n');
    const std::string line = text.substr(0, nl);
    text = nl == std::string::npos ? std::string() : text.substr(nl + 1);
    if (!line.empty()) g_web->PostWebMessageAsString(U2W(line).c_str());
  }
}

void onControllerReady() {
  g_ctrl->get_CoreWebView2(&g_web);
  ComPtr<ICoreWebView2Settings> st;
  g_web->get_Settings(&st);
  if (st) {
    st->put_IsStatusBarEnabled(FALSE);
    st->put_AreDefaultContextMenusEnabled(FALSE);
    st->put_IsZoomControlEnabled(FALSE);
  }

  // The page's files travel with the exe in web\, served as https://thunderperform.local/*.
  std::wstring dir;
  {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    PathRemoveFileSpecW(exe);
    dir = std::wstring(exe) + L"\\web";
  }
  ComPtr<ICoreWebView2_3> web3;
  if (SUCCEEDED(g_web.As(&web3)) && web3) {
    web3->SetVirtualHostNameToFolderMapping(kHost, dir.c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
  }

  EventRegistrationToken tok;
  // Page -> host: only the app's own page may talk to the host.
  g_web->add_WebMessageReceived(
      Callback<ICoreWebView2WebMessageReceivedEventHandler>([](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
        try {
          LPWSTR src = nullptr;
          args->get_Source(&src);
          const std::string from = src ? W2U(src) : std::string();
          CoTaskMemFree(src);
          if (from.rfind("https://thunderperform.local/", 0) != 0 && from.rfind("https://thunderperform.local", 0) != 0) return S_OK;
          LPWSTR msg = nullptr;
          if (SUCCEEDED(args->TryGetWebMessageAsString(&msg)) && msg) {
            const std::string text = W2U(msg);
            CoTaskMemFree(msg);
            if (g_host) {
              const std::string reply = g_host->handle(text);
              if (!reply.empty() && g_web) g_web->PostWebMessageAsString(U2W(reply).c_str());
            }
          }
        } catch (...) {
        }
        return S_OK;
      }).Get(),
      &tok);

  // The window only ever shows the app.
  g_web->add_NavigationStarting(
      Callback<ICoreWebView2NavigationStartingEventHandler>([](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
        LPWSTR u = nullptr;
        args->get_Uri(&u);
        const std::wstring url = u ? u : L"";
        CoTaskMemFree(u);
        if (url.rfind(L"https://thunderperform.local/", 0) != 0) args->put_Cancel(TRUE);
        return S_OK;
      }).Get(),
      &tok);

  resizeWeb();
  g_web->Navigate(kPageUrl);
}

void createWebView() {
  auto options = Make<CoreWebView2EnvironmentOptions>();
  // As Thunder Plus's shells: audio may start without a click first, and a window in the background is not throttled.
  options->put_AdditionalBrowserArguments(
      L"--autoplay-policy=no-user-gesture-required --disable-renderer-backgrounding --disable-background-timer-throttling");
  wchar_t local[MAX_PATH];
  std::wstring dataDir;
  if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, local))) {
    dataDir = std::wstring(local) + L"\\Thunder Perform\\WebView2";
    CreateDirectoryW((std::wstring(local) + L"\\Thunder Perform").c_str(), nullptr);
  }
  const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
      nullptr, dataDir.empty() ? nullptr : dataDir.c_str(), options.Get(),
      Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([](HRESULT r, ICoreWebView2Environment* env) -> HRESULT {
        if (FAILED(r) || !env) {
          MessageBoxW(g_hwnd, L"WebView2 could not start. Install the Microsoft Edge WebView2 Runtime.", L"Thunder Perform", MB_ICONERROR);
          return r;
        }
        g_env = env;
        env->CreateCoreWebView2Controller(
            g_hwnd, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>([](HRESULT r2, ICoreWebView2Controller* c) -> HRESULT {
              if (FAILED(r2) || !c) return r2;
              g_ctrl = c;
              onControllerReady();
              return S_OK;
            }).Get());
        return S_OK;
      }).Get());
  if (FAILED(hr)) MessageBoxW(g_hwnd, L"WebView2 could not start. Install the Microsoft Edge WebView2 Runtime.", L"Thunder Perform", MB_ICONERROR);
}

LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_SIZE:
      resizeWeb();
      return 0;
    case WM_TIMER:
      if (w == TIMER_TICK) pumpHost();
      return 0;
    case WM_GETMINMAXINFO: {
      auto* mm = (MINMAXINFO*)l;
      mm->ptMinTrackSize.x = 380;
      mm->ptMinTrackSize.y = 500;
      return 0;
    }
    case WM_DESTROY:
      KillTimer(h, TIMER_TICK);
      g_host.reset();
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  bool selftest = false, nullAudio = false;
  std::string report;
  for (int i = 1; i < argc; i++) {
    const std::wstring a = argv[i];
    if (a == L"--selftest") selftest = true;
    else if (a == L"--null-audio") nullAudio = true;
    else if (a == L"--report" && i + 1 < argc) report = W2U(argv[++i]);
  }
  if (selftest) runSelfTest(report);   // never returns

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof wc;
  wc.lpfnWndProc = wndProc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.hbrBackground = CreateSolidBrush(RGB(0x0e, 0x0b, 0x12));
  wc.lpszClassName = kClassName;
  RegisterClassExW(&wc);
  g_hwnd = CreateWindowExW(0, kClassName, L"Thunder Perform", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1100, 760,
                           nullptr, nullptr, inst, nullptr);

  tp::HostOptions o;
  o.nullAudio = nullAudio;
  o.platform = "windows";
  o.enginePin = TP_ENGINE_PIN;
  g_host.reset(new tp::HostCore(o));

  ShowWindow(g_hwnd, show == SW_HIDE ? SW_SHOWNORMAL : show);
  SetTimer(g_hwnd, TIMER_TICK, 50, nullptr);
  createWebView();

  MSG msg;
  int rc;
  while ((rc = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  g_host.reset();
  if (g_ctrl) g_ctrl->Close();
  g_web.Reset();
  g_ctrl.Reset();
  g_env.Reset();
  CoUninitialize();
  return rc == -1 ? 1 : (int)msg.wParam;
}
