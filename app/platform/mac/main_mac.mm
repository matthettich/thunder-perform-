// The Mac app: a Cocoa window with a MetalKit view, Dear ImGui drawn with Metal, and the shared host (engine +
// CoreAudio) in the same process. No web view, no page: the UI is app/ui/ui.cpp, compiled into every shell.
//
//   Thunder Perform.app/Contents/MacOS/Thunder Perform [--selftest [--null-audio] [--seconds N] [--report FILE]]
//                                                    [--set FILE.tpset]
//
// `--selftest` is the phase 0 gate without a window (CI runs it: a runner has no sound card).
// `--set` opens a .tpset instead of the starter set; its folder is what the set's stored audio paths are relative to.
//
// The shell also owns the native file dialogs (Ui::setFileChooser): NSOpenPanel and NSSavePanel, run app-modally on this
// thread (decision 28). The UI asks for one from inside a frame, and a modal panel runs a nested run loop, so the view's
// draw is held off while one is open — a display-link callback must not start a second ImGui frame under the first.
#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <MetalKit/MetalKit.h>
#import <QuartzCore/QuartzCore.h>

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include "host.h"
#include "imgui.h"
#include "imgui_impl_metal.h"
#include "imgui_impl_osx.h"
#include "midi_in.h"
#include "ui.h"

#ifndef TP_ENGINE_PIN
#define TP_ENGINE_PIN "unknown"
#endif
#ifndef TP_APP_PLATFORM
#define TP_APP_PLATFORM "unknown"
#endif

namespace {

// `--null-audio` for the windowed app too: it is what showing the UI on a machine with no sound card needs, and a
// windowless run always uses the null output anyway. `--set` names a .tpset to open instead of the starter set.
bool gNullAudio = false;
std::string gSetPath;

// True while a file panel is open, so -drawInMTKView can leave the frame alone (see the top of this file).
bool gDialogOpen = false;

// The shell's file dialog (tp::ui::FileChooser). A cancel is `false` with no error; `user` is unused because the panel is
// app-modal (it is opened from inside a frame, so it is not parented to the window as a sheet).
bool chooseFile(void* user, const tp::ui::FileRequest& request, std::string* path, std::string* error) {
  (void)user;
  const bool save = request.purpose == tp::ui::FilePurpose::SaveSet;
  // A set, opened or saved, is a .tpset; the import takes an audio file (decision 31).
  const bool set = request.purpose != tp::ui::FilePurpose::OpenAudio;
  NSSavePanel* panel = save ? [NSSavePanel savePanel] : (NSSavePanel*)[NSOpenPanel openPanel];
  if (!save) {
    NSOpenPanel* open = (NSOpenPanel*)panel;
    open.canChooseFiles = YES;
    open.canChooseDirectories = NO;
    open.allowsMultipleSelection = NO;
    open.resolvesAliases = YES;
  }
  panel.title = [NSString stringWithUTF8String:request.title.c_str()];
  panel.allowedFileTypes = set ? @[ @"tpset" ] : @[ @"wav", @"aif", @"aiff", @"aifc", @"flac", @"mp3", @"ogg", @"oga", @"thunder", @"json" ];
  // allowedFileTypes is deprecated in 12.0, still the one API every SDK has
  if (save && !request.suggested.empty()) {
    panel.nameFieldStringValue = [NSString stringWithUTF8String:request.suggested.c_str()];
  }
  if (!request.folder.empty()) {
    panel.directoryURL = [NSURL fileURLWithPath:[NSString stringWithUTF8String:request.folder.c_str()]
                                    isDirectory:YES];
  }

  gDialogOpen = true;
  const NSModalResponse answer = [panel runModal];
  gDialogOpen = false;

  if (answer == NSModalResponseCancel) return false;   // the person closed it: not an error
  NSString* chosen = panel.URL.path;
  if (answer != NSModalResponseOK || chosen == nil) {
    if (error) *error = "the file dialog did not return a file";
    return false;
  }
  if (path) *path = chosen.UTF8String ? std::string(chosen.UTF8String) : std::string();
  return true;
}

// The folder for the app's own files, made if it is not there. "" when there is none to be had.
std::string profileFolder() {
  NSString* base =
      NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject;
  if (base == nil) return std::string();
  NSString* folder = [base stringByAppendingPathComponent:@"Thunder Perform"];
  NSError* why = nil;
  if (![[NSFileManager defaultManager] createDirectoryAtPath:folder
                                 withIntermediateDirectories:YES
                                                  attributes:nil
                                                       error:&why]) {
    NSLog(@"Thunder Perform: cannot make %@: %@", folder, why);
    return std::string();
  }
  return std::string(folder.fileSystemRepresentation);
}

// The General MIDI font, which the build puts in the app's Resources. "" when it is not there.
std::string gmFontPath() {
  NSString* path = [[NSBundle mainBundle] pathForResource:@"FluidR3Mono_GM" ofType:@"sf3"];
  return path == nil ? std::string() : std::string(path.fileSystemRepresentation);
}

// Returns the process exit code when the command line asked for a headless run, -1 to open the window.
int runHeadless(int argc, char** argv) {
  bool selftest = false;
  double seconds = 1.0;
  std::string report;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    if (a == "--selftest") selftest = true;
    else if (a == "--null-audio") gNullAudio = true;
    else if (a == "--set" && i + 1 < argc) gSetPath = argv[++i];
    else if (a == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
    else if (a == "--report" && i + 1 < argc) report = argv[++i];
  }
  if (!selftest) return -1;
  return tp::runSelfTest(seconds, report);
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// The view: a MetalKit view that draws the app's frames.
// ---------------------------------------------------------------------------------------------
@interface TPViewController : NSViewController <MTKViewDelegate, NSWindowDelegate>
// Stops MIDI and the host (engine and device) when the window closes or the app quits, whichever comes first.
- (void)stopHost;
- (void)pumpWhenNotDrawing;
// YES when the app may close now; else the window shows the question about unsaved work (decision 67).
- (BOOL)mayClose;
@end

@implementation TPViewController {
  std::unique_ptr<tp::HostCore> _host;
  std::unique_ptr<tp::ui::Ui> _ui;
  std::unique_ptr<tp::midi::Input> _midi;
  NSTimer* _pumpTimer;        // takes MIDI while the view is not drawing
  CFTimeInterval _lastDraw;   // when the last frame ran
  BOOL _terminating;          // the question was answered: terminate has been asked for
  id<MTLDevice> _device;
  id<MTLCommandQueue> _queue;
}

- (instancetype)init {
  self = [super initWithNibName:nil bundle:nil];
  if (!self) return nil;

  _device = MTLCreateSystemDefaultDevice();
  if (!_device) {
    NSLog(@"Thunder Perform needs Metal; this Mac has no Metal device");
    return nil;
  }
  _queue = [_device newCommandQueue];   // after the check: messaging nil is harmless, but the order should read right

  tp::HostOptions options;
  options.platform = TP_APP_PLATFORM;
  options.enginePin = TP_ENGINE_PIN;
  options.nullAudio = gNullAudio;
  _host.reset(new tp::HostCore(options));

  tp::ui::Display display;
  display.d = (float)(NSScreen.mainScreen.backingScaleFactor > 0 ? NSScreen.mainScreen.backingScaleFactor : 2.0);
  display.unitsArePixels = false;   // the view's coordinates are points
  display.platform = TP_APP_PLATFORM;
  display.touch = false;
  tp::ui::init(display);

  _ui.reset(new tp::ui::Ui(*_host));
  _ui->setFileChooser(&chooseFile);
  _ui->setGmFont(tp::fontFileReader(gmFontPath()));
  const std::string profile = profileFolder();
  _ui->setProfileFolder(profile);
  if (!profile.empty()) _ui->setAutosave(profile + "/autosave.tpset", 30.0);
  _midi = tp::midi::openInput();
  _ui->setMidiInput(_midi.get());
  if (!gSetPath.empty()) {
    std::string why;
    if (!_ui->loadSet(gSetPath, &why)) {
      // the reason is in the window's state line; the starter set stays open
      NSLog(@"Thunder Perform: could not open %s: %s", gSetPath.c_str(), why.c_str());
    }
  } else {
    std::string why;
    if (!_ui->restoreAutosave(&why) && !why.empty()) NSLog(@"Thunder Perform: could not restore the autosave: %s", why.c_str());
  }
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
  // A hidden or minimised window stops drawing, and the controllers must go on playing. In the common modes, so a
  // menu or a window being resized does not stop it either.
  __weak TPViewController* weakSelf = self;
  _pumpTimer = [NSTimer timerWithTimeInterval:0.01
                                      repeats:YES
                                        block:^(NSTimer* timer) {
                                          [weakSelf pumpWhenNotDrawing];
                                        }];
  [[NSRunLoop mainRunLoop] addTimer:_pumpTimer forMode:NSRunLoopCommonModes];
  [NSApp activateIgnoringOtherApps:YES];
}

- (void)pumpWhenNotDrawing {
  if (gDialogOpen || CACurrentMediaTime() - _lastDraw <= 0.05) return;
  _ui->pump();
}

- (void)drawInMTKView:(MTKView*)view {
  if (gDialogOpen) return;   // a modal panel is running a nested loop: no second frame under the one that opened it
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
  _lastDraw = CACurrentMediaTime();
  ImGui::Render();

  pass.colorAttachments[0].clearColor =
      MTLClearColorMake(tp::ui::kBackground[0], tp::ui::kBackground[1], tp::ui::kBackground[2], 1.0);
  id<MTLRenderCommandEncoder> encoder = [buffer renderCommandEncoderWithDescriptor:pass];
  ImGui_ImplMetal_RenderDrawData(ImGui::GetDrawData(), buffer, encoder);
  [encoder endEncoding];
  [buffer presentDrawable:view.currentDrawable];
  [buffer commit];

  if (_ui->quitting() && !_terminating) {   // after this frame, not from inside it
    _terminating = YES;
    dispatch_async(dispatch_get_main_queue(), ^{
      [NSApp terminate:nil];
    });
  }
}

- (void)mtkView:(MTKView*)view drawableSizeWillChange:(CGSize)size {}

- (void)viewWillAppear {
  [super viewWillAppear];
  self.view.window.delegate = self;
}

// The host's engine and device are process-wide, not the window's: both the close and the quit path call this, and
// HostCore::stop is idempotent, so whichever comes second is a no-op.
- (void)stopHost {
  [_pumpTimer invalidate];
  _pumpTimer = nil;
  _ui->setMidiInput(nullptr);
  _midi.reset();
  _host->stop();
}

// Cancel now and terminate later, rather than NSTerminateLater: that runs the loop in a mode of its own, and the
// question has to be drawn and pressed.
- (BOOL)mayClose {
  if (!_ui) return YES;
  _ui->autosaveNow();   // should the system not wait for an answer
  if (_ui->askQuit()) return YES;
  NSWindow* window = self.view.window;
  [NSApp unhide:nil];
  [window deminiaturize:nil];
  [window makeKeyAndOrderFront:nil];
  [NSApp activateIgnoringOtherApps:YES];
  return NO;
}

// The red button goes the same way as Quit.
- (BOOL)windowShouldClose:(NSWindow*)sender {
  return [self mayClose];
}

- (void)windowWillClose:(NSNotification*)notification {
  [self stopHost];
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
@property(nonatomic, strong) id<NSObject> activity;   // held for the app's life: no App Nap while it plays
@end

@implementation TPAppDelegate

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
  return YES;
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender {
  TPViewController* view = (TPViewController*)self.window.contentViewController;
  if (![view respondsToSelector:@selector(mayClose)]) return NSTerminateNow;
  return [view mayClose] ? NSTerminateNow : NSTerminateCancel;
}

// Cmd+Q, or anything else that terminates without a window close first: stopping the host here closes the device and
// destroys the engine in that order, instead of leaving both to process teardown (review, "smaller items").
- (void)applicationWillTerminate:(NSNotification*)notification {
  TPViewController* view = (TPViewController*)self.window.contentViewController;
  if ([view respondsToSelector:@selector(stopHost)]) [view stopHost];
}

- (instancetype)init {
  if (!(self = [super init])) return nil;
  self.activity = [[NSProcessInfo processInfo]
      beginActivityWithOptions:NSActivityUserInitiated | NSActivityLatencyCritical
                        reason:@"Playing clips from a controller"];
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
