// The app's audio output. One interface, three real backends through miniaudio (AAudio on Android, WASAPI on
// Windows, CoreAudio on the Mac) and a paced null output for CI and headless tests.
//
// AUDIO THREAD: the callback runs on the device's own thread and owns the engine (thunder_process). It must not
// allocate, lock or log: HostCore::onAudio only writes atomics there.
#ifndef TP_AUDIO_H
#define TP_AUDIO_H

#include <memory>
#include <string>

namespace tp {

class AudioOut {
 public:
  // `interleaved` is f32, `frames` frames of `channels` each (2 or more). Called on the audio thread.
  using Callback = void (*)(float* interleaved, int frames, int channels, void* user);

  virtual ~AudioOut() = default;
  // Opens and starts the output. `sampleRate` 0 = the device's own. On success *outRate is the rate the
  // callback will be called at (the engine is created for it). `error` says why when it returns false.
  virtual bool open(int sampleRate, int blockFrames, Callback cb, void* user, int* outRate, std::string* error) = 0;
  virtual void close() = 0;
  // False for an output that was open and has stopped by itself (a route change it could not follow).
  virtual bool alive() const { return true; }
};

// The real device. Only for builds that compile a backend (see audio.cpp): Android, Windows, macOS. On a Linux
// desktop build this returns nullptr (no backend compiled: the app's targets are the phone, the Mac and Windows).
std::unique_ptr<AudioOut> makeDeviceAudioOut();

// Silence, paced in real time by its own thread: CI runners and tests have no sound card. The callback runs
// exactly as it would with a device, so the engine sees a real audio clock.
std::unique_ptr<AudioOut> makeNullAudioOut();

}  // namespace tp
#endif
