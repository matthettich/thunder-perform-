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
  // `interleaved` is stereo f32, `frames` frames (2 * frames floats). Called on the audio thread.
  using Callback = void (*)(float* interleaved, int frames, void* user);

  virtual ~AudioOut() = default;
  // Opens and starts the output. `sampleRate` 0 = the device's own. On success *outRate is the rate the
  // callback will be called at (the engine is created for it). `error` says why when it returns false.
  virtual bool open(int sampleRate, int blockFrames, Callback cb, void* user, int* outRate, std::string* error) = 0;
  virtual void close() = 0;
  // Frames in one callback (the engine's block); 0 before open.
  virtual int blockFrames() const = 0;
};

// The real device. Only for builds that compile a backend (see audio.cpp): Android, Windows, macOS. On a Linux
// desktop build this returns nullptr (no backend compiled: the app's targets are the phone, the Mac and Windows).
std::unique_ptr<AudioOut> makeDeviceAudioOut();

// Silence, paced in real time by its own thread: CI runners and tests have no sound card. The callback runs
// exactly as it would with a device, so the engine sees a real audio clock.
std::unique_ptr<AudioOut> makeNullAudioOut();

}  // namespace tp
#endif
