// The Mac app: a Cocoa window with a MetalKit view, Dear ImGui drawn with Metal, and the shared host (engine +
// CoreAudio) in the same process. No web view, no page: the UI is app/ui/ui.cpp, compiled into every shell.
//
//   Thunder Perform.app/Contents/MacOS/Thunder Perform [--selftest [--null-audio] [--seconds N] [--report FILE]]
//
// `--selftest` is the phase 0 gate without a window (CI runs it: a runner has no sound card).
#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <MetalKit/MetalKit.h>

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include "host.h"
#include "imgui.h"
#include "imgui_impl_metal.h"
#include "imgui_impl_osx.h"
#include "ui.h"

#ifndef TP_ENGINE_PIN
#define TP_ENGINE_PIN "unknown"
#endif
#ifndef TP_APP_PLATFORM
#define TP_APP_PLATFORM "unknown"
#endif

namespace {

void writeReport(const std::string& path, const std::string& text) {
  if (path.empty()) return;
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return;
  std::fwrite(text.data(), 1, text.size(), f);
  std::fclose(f);
}

std::string toneJson(const tp::HostCore::ToneResult& r) {
  char b[512];
  std::snprintf(b, sizeof b,
                "{\"ok\":%s,\"rms\":%.6f,\"peak\":%.6f,\"silenceRms\":%.9f,\"frames\":%lld,\"sr\":%d,\"error\":\"%s\"}",
                r.ok ? "true" : "false", r.rms, r.peak, r.silenceRms, (long long)r.frames, r.sampleRate,
                r.error.c_str());
  return b;
}

// Returns the process exit code when the command line asked for a headless run, -1 to open the window.
int runHeadless(int argc, char** argv) {
  bool selftest = false;
  double seconds = 1.0;
  std::string report;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    if (a == "--selftest") selftest = true;
    else if (a == "--null-audio") continue;   // a windowless run always uses the null output
    else if (a == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
    else if (a == "--report" && i + 1 < argc) report = argv[++i];
  }
  if (!selftest) return -1;
  const tp::HostCore::ToneResult r = tp::HostCore::selfTest(seconds);
  const std::string json = toneJson(r);
  std::printf("SELFTEST %s\n%s\n", r.ok ? "PASS" : "FAIL", json.c_str());
  writeReport(report, json + "\n");
  return r.ok ? 0 : 1;
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// The view: a MetalKit view that draws the app's frames.
// ---------------------------------------------------------------------------------------------
@interface TPViewController : NSViewController <MTKViewDelegate, NSWindowDelegate>
@end

@implementation TPViewController {
  std::unique_ptr<tp::HostCore> _host;
  std::unique_ptr<tp::ui::Ui> _ui;
  id<MTLDevice> _device;
  id<MTLCommandQueue> _queue;
}

- (instancetype)init {
  self = [super initWithNibName:nil bundle:nil];
  if (!self) return nil;

  _device = MTLCreateSystemDefaultDevice();
  _queue = [_device newCommandQueue];
  if (!_device) {
    NSLog(@"Thunder Perform needs Metal; this Mac has no Metal device");
    return nil;
  }

  tp::HostOptions options;
  options.platform = TP_APP_PLATFORM;
  options.enginePin = TP_ENGINE_PIN;
  _host.reset(new tp::HostCore(options));

  tp::ui::Display display;
  display.d = (float)(NSScreen.mainScreen.backingScaleFactor > 0 ? NSScreen.mainScreen.backingScaleFactor : 2.0);
  display.unitsArePixels = false;   // the view's coordinates are points
  display.platform = TP_APP_PLATFORM;
  display.touch = false;
  tp::ui::init(display);

  _ui.reset(new tp::ui::Ui(*_host));
  return self;
}

- (void)loadView {
  MTKView* view = [[MTKView alloc] initWithFrame:NSMakeRect(0, 0, 1280, 800)];
  view.device = _device;
  view.delegate = self;
  view.preferredFramesPerSecond = 60;
  view.enableSetNeedsDisplay = NO;
  self.view = view;
}

- (void)viewDidLoad {
  [super viewDidLoad];
  ImGui_ImplOSX_Init(self.view);
  ImGui_ImplMetal_Init(_device);
  _ui->start();
  [NSApp activateIgnoringOtherApps:YES];
}

- (void)drawInMTKView:(MTKView*)view {
  ImGuiIO& io = ImGui::GetIO();
  io.DisplaySize = ImVec2(view.bounds.size.width, view.bounds.size.height);
  CGFloat scale = view.window.screen.backingScaleFactor ?: NSScreen.mainScreen.backingScaleFactor ?: 2.0;
  io.DisplayFramebufferScale = ImVec2((float)scale, (float)scale);

  id<MTLCommandBuffer> buffer = [_queue commandBuffer];
  MTLRenderPassDescriptor* pass = view.currentRenderPassDescriptor;
  if (pass == nil) {
    [buffer commit];
    return;
  }

  ImGui_ImplMetal_NewFrame(pass);
  ImGui_ImplOSX_NewFrame(view);
  ImGui::NewFrame();
  _ui->frame();
  ImGui::Render();

  pass.colorAttachments[0].clearColor =
      MTLClearColorMake(tp::ui::kBackground[0], tp::ui::kBackground[1], tp::ui::kBackground[2], 1.0);
  id<MTLRenderCommandEncoder> encoder = [buffer renderCommandEncoderWithDescriptor:pass];
  ImGui_ImplMetal_RenderDrawData(ImGui::GetDrawData(), buffer, encoder);
  [encoder endEncoding];
  [buffer presentDrawable:view.currentDrawable];
  [buffer commit];
}

- (void)mtkView:(MTKView*)view drawableSizeWillChange:(CGSize)size {}

- (void)viewWillAppear {
  [super viewWillAppear];
  self.view.window.delegate = self;
}

- (void)windowWillClose:(NSNotification*)notification {
  _host->stop();
  ImGui_ImplMetal_Shutdown();
  ImGui_ImplOSX_Shutdown();
  tp::ui::shutdown();
}

@end

// ---------------------------------------------------------------------------------------------
// The app: one window, no menu bar worth speaking of, quits with the window.
// ---------------------------------------------------------------------------------------------
@interface TPAppDelegate : NSObject <NSApplicationDelegate>
@property(nonatomic, strong) NSWindow* window;
@end

@implementation TPAppDelegate

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
  return YES;
}

- (instancetype)init {
  if (!(self = [super init])) return nil;
  NSViewController* root = [[TPViewController alloc] init];
  if (!root) return nil;   // no Metal: nothing to show
  self.window = [[NSWindow alloc]
      initWithContentRect:NSMakeRect(0, 0, 1280, 800)
                styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable |
                          NSWindowStyleMaskMiniaturizable
                  backing:NSBackingStoreBuffered
                    defer:NO];
  self.window.contentViewController = root;
  self.window.title = @"Thunder Perform";
  [self.window center];
  [self.window makeKeyAndOrderFront:self];
  return self;
}

@end

int main(int argc, char** argv) {
  @autoreleasepool {
    const int headless = runHeadless(argc, argv);
    if (headless >= 0) return headless;

    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    TPAppDelegate* delegate = [[TPAppDelegate alloc] init];
    if (!delegate.window) {
      std::fprintf(stderr, "Thunder Perform could not create its window (Metal is required)\n");
      return 1;
    }
    NSApp.delegate = delegate;
    [NSApp activateIgnoringOtherApps:YES];
    [NSApp run];
  }
  return 0;
}
