// The Mac shell: one Cocoa window with a WKWebView showing the app's page, and the shared host (tp::HostCore)
// behind it. The host owns the engine and miniaudio's CoreAudio output; this file only moves messages between the
// page and the host (docs/ARCHITECTURE.md).
//
// The page is served from the app bundle's Resources/web through a WKURLSchemeHandler on app://perform/.
// Options: --selftest [--report FILE] (the engine's test tone, headless, exit 0/1), --null-audio.
#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include "host.h"

static std::string S(NSString* s) {
  const char* c = s ? [s UTF8String] : nullptr;
  return c ? std::string(c) : std::string();
}
static NSString* N(const std::string& s) {
  NSString* r = [NSString stringWithUTF8String:s.c_str()];
  return r ? r : @"";
}
// A JavaScript string literal for `text` (JSON-encoded: quotes, backslashes and newlines are safe).
static NSString* jsString(const std::string& text) {
  NSArray* one = @[ N(text) ];
  NSData* d = [NSJSONSerialization dataWithJSONObject:one options:0 error:nil];
  if (!d) return @"\"\"";
  NSString* s = [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding];
  if (!s || s.length < 2) return @"\"\"";
  return [s substringWithRange:NSMakeRange(1, s.length - 2)];
}

// ---- app://perform/ -> the bundled web folder -----------------------------------------------------------------
@interface TPScheme : NSObject <WKURLSchemeHandler>
@property(nonatomic, copy) NSString* root;
@end

@implementation TPScheme
- (void)webView:(WKWebView*)webView startURLSchemeTask:(id<WKURLSchemeTask>)task {
  NSString* path = task.request.URL.path;
  if ([path hasPrefix:@"/"]) path = [path substringFromIndex:1];
  if (path.length == 0) path = @"index.html";
  NSString* file = [self.root stringByAppendingPathComponent:path];
  NSData* body = [NSData dataWithContentsOfFile:file];
  NSString* ext = file.pathExtension.lowercaseString;
  NSString* type = @"application/octet-stream";
  if ([ext isEqualToString:@"html"]) type = @"text/html; charset=utf-8";
  else if ([ext isEqualToString:@"js"]) type = @"text/javascript; charset=utf-8";
  else if ([ext isEqualToString:@"css"]) type = @"text/css; charset=utf-8";
  else if ([ext isEqualToString:@"json"]) type = @"application/json";
  else if ([ext isEqualToString:@"svg"]) type = @"image/svg+xml";
  else if ([ext isEqualToString:@"png"]) type = @"image/png";
  NSInteger status = body ? 200 : 404;
  NSDictionary* headers = @{ @"Content-Type" : type, @"Content-Length" : [NSString stringWithFormat:@"%lu", (unsigned long)(body ? body.length : 0)] };
  NSHTTPURLResponse* resp = [[NSHTTPURLResponse alloc] initWithURL:task.request.URL statusCode:status HTTPVersion:@"HTTP/1.1" headerFields:headers];
  [task didReceiveResponse:resp];
  if (body.length) [task didReceiveData:body];
  [task didFinish];
}
- (void)webView:(WKWebView*)webView stopURLSchemeTask:(id<WKURLSchemeTask>)task {}
@end

static bool g_nullAudio = false;   // --null-audio: no device (a machine with no sound card, or a test)

@interface TPApp : NSObject <NSApplicationDelegate, WKScriptMessageHandler, WKNavigationDelegate>
@end

@implementation TPApp {
  NSWindow* _win;
  WKWebView* _web;
  NSTimer* _timer;
  std::unique_ptr<tp::HostCore> _host;
}

- (void)applicationDidFinishLaunching:(NSNotification*)note {
  const std::string pin = TP_ENGINE_PIN;
  tp::HostOptions o;
  o.platform = "mac";
  o.enginePin = pin;
  o.nullAudio = g_nullAudio;
  _host.reset(new tp::HostCore(o));

  WKWebViewConfiguration* cfg = [[WKWebViewConfiguration alloc] init];
  TPScheme* scheme = [[TPScheme alloc] init];
  scheme.root = [[[NSBundle mainBundle] resourcePath] stringByAppendingPathComponent:@"web"];
  [cfg setURLSchemeHandler:scheme forURLScheme:@"app"];
  cfg.mediaTypesRequiringUserActionForPlayback = WKAudiovisualMediaTypeNone;   // audio may start without a click
  [cfg.userContentController addScriptMessageHandler:self name:@"tp"];

  NSRect frame = NSMakeRect(0, 0, 1100, 760);
  _win = [[NSWindow alloc] initWithContentRect:frame
                                    styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                                      backing:NSBackingStoreBuffered
                                        defer:NO];
  _win.title = @"Thunder Perform";
  _win.minSize = NSMakeSize(380, 500);
  _win.releasedWhenClosed = NO;
  [_win center];
  _web = [[WKWebView alloc] initWithFrame:frame configuration:cfg];
  _web.navigationDelegate = self;
  _web.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  _win.contentView = _web;
  [self buildMenu];
  [_win makeKeyAndOrderFront:nil];
  [NSApp activateIgnoringOtherApps:YES];

  // Host -> page, ten times a second: one `window.__tpReceive("line")` per line.
  _timer = [NSTimer scheduledTimerWithTimeInterval:0.05 repeats:YES block:^(NSTimer*) {
    [self pump];
  }];

  [_web loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:@"app://perform/index.html"]]];
}

- (void)buildMenu {
  NSMenu* bar = [[NSMenu alloc] init];
  NSMenuItem* appItem = [[NSMenuItem alloc] init];
  [bar addItem:appItem];
  NSMenu* app = [[NSMenu alloc] init];
  [app addItemWithTitle:@"Hide Thunder Perform" action:@selector(hide:) keyEquivalent:@"h"];
  [app addItem:[NSMenuItem separatorItem]];
  [app addItemWithTitle:@"Quit Thunder Perform" action:@selector(terminate:) keyEquivalent:@"q"];
  appItem.submenu = app;
  NSMenuItem* editItem = [[NSMenuItem alloc] init];
  [bar addItem:editItem];
  NSMenu* edit = [[NSMenu alloc] initWithTitle:@"Edit"];
  [edit addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
  [edit addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
  [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
  editItem.submenu = edit;
  [NSApp setMainMenu:bar];
}

// UI thread, on a timer: everything the host has said since the last call, one call per line.
- (void)pump {
  if (!_host || !_web) return;
  std::string text = _host->drain();
  while (!text.empty()) {
    const size_t nl = text.find('\n');
    const std::string line = text.substr(0, nl);
    text = nl == std::string::npos ? std::string() : text.substr(nl + 1);
    if (line.empty()) continue;
    NSString* js = [NSString stringWithFormat:@"window.__tpReceive(%@)", jsString(line)];
    [_web evaluateJavaScript:js completionHandler:nil];
  }
}

// Page -> host: only the app's own page (app://perform) may talk to the host.
- (void)userContentController:(WKUserContentController*)c didReceiveScriptMessage:(WKScriptMessage*)m {
  WKSecurityOrigin* origin = m.frameInfo.securityOrigin;
  if (!m.frameInfo.isMainFrame || !origin) return;
  if (![origin.protocol isEqualToString:@"app"] || ![origin.host isEqualToString:@"perform"]) return;
  if (![m.body isKindOfClass:[NSString class]] || !_host) return;
  const std::string reply = _host->handle(S((NSString*)m.body));
  if (!reply.empty()) {
    NSString* js = [NSString stringWithFormat:@"window.__tpReceive(%@)", jsString(reply)];
    [_web evaluateJavaScript:js completionHandler:nil];
  }
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)a { return YES; }
- (void)applicationWillTerminate:(NSNotification*)n {
  if (_host) _host->stop();
}
@end

// --selftest: no window, no web view: the engine's tone through the host's audio path.
static int runSelfTest(const std::string& reportPath) {
  const tp::HostCore::ToneResult r = tp::HostCore::selfTest(1.0);
  char b[512];
  std::snprintf(b, sizeof b, "{\"ok\":%s,\"rms\":%.6f,\"peak\":%.6f,\"silenceRms\":%.9f,\"frames\":%lld,\"sr\":%d,\"error\":\"%s\"}",
                r.ok ? "true" : "false", r.rms, r.peak, r.silenceRms, (long long)r.frames, r.sampleRate, r.error.c_str());
  const std::string text = std::string("SELFTEST ") + (r.ok ? "PASS" : "FAIL") + "\n" + b + "\n";
  if (!reportPath.empty()) {
    FILE* f = std::fopen(reportPath.c_str(), "wb");
    if (f) {
      std::fwrite(text.data(), 1, text.size(), f);
      std::fclose(f);
    }
  }
  std::fputs(text.c_str(), stdout);
  std::fflush(stdout);
  return r.ok ? 0 : 1;
}

int main(int argc, const char* argv[]) {
  @autoreleasepool {
    bool selftest = false;
    std::string report;
    for (int i = 1; i < argc; i++) {
      const std::string a = argv[i];
      if (a == "--selftest") selftest = true;
      else if (a == "--null-audio") g_nullAudio = true;
      else if (a == "--report" && i + 1 < argc) report = argv[++i];
    }
    if (selftest) return runSelfTest(report);

    NSApplication* app = [NSApplication sharedApplication];
    [app setActivationPolicy:NSApplicationActivationPolicyRegular];
    TPApp* delegate = [[TPApp alloc] init];
    app.delegate = delegate;
    [app run];
  }
  return 0;
}
