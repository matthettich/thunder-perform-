// MIDI in on Windows: WinMM's input devices, every one that will open (midi_in.h). WinMM says nothing when a device is
// plugged in or taken out, so poll() looks once a second.
#include <windows.h>

#include <mmsystem.h>

#include <mutex>

#include "midi_in.h"

namespace tp {
namespace midi {
namespace {

// One open device. The callback gets a pointer to this, so it stays until the handle is closed; its queue is taken away
// first, under the lock, so nothing arrives while the device is being closed.
struct Device {
  std::mutex lock;
  session::MidiQueue* queue = nullptr;
  HMIDIIN handle = nullptr;
  std::string name;
};

// On the driver's thread. No midiIn* call may be made from here.
void CALLBACK received(HMIDIIN, UINT message, DWORD_PTR instance, DWORD_PTR param, DWORD_PTR) {
  if (message != MIM_DATA || !instance) return;
  session::MidiMessage out;
  out.status = (uint8_t)(param & 0xff);
  if (out.status < 0x80 || out.status > 0xef) return;   // channel messages only
  out.data1 = (uint8_t)((param >> 8) & 0x7f);
  // program change and channel pressure have one data byte
  out.data2 = out.kind() == 0xc0 || out.kind() == 0xd0 ? (uint8_t)0 : (uint8_t)((param >> 16) & 0x7f);
  Device* device = reinterpret_cast<Device*>(instance);
  std::lock_guard<std::mutex> lock(device->lock);
  if (device->queue) device->queue->push(out);
}

std::string toUtf8(const wchar_t* s) {
  if (!s || !*s) return std::string();
  const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
  if (n <= 1) return std::string();
  std::string out((size_t)n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, s, -1, &out[0], n, nullptr, nullptr);
  out.resize((size_t)n - 1);
  return out;
}

// The devices there are now, by index. One whose name cannot be read keeps its place with an empty one.
std::vector<std::wstring> present() {
  std::vector<std::wstring> names;
  const UINT count = midiInGetNumDevs();
  for (UINT i = 0; i < count; i++) {
    MIDIINCAPSW caps = {};
    const bool ok = midiInGetDevCapsW(i, &caps, (UINT)sizeof(caps)) == MMSYSERR_NOERROR;
    names.push_back(ok ? std::wstring(caps.szPname) : std::wstring());
  }
  return names;
}

class WinInput : public Input {
 public:
  WinInput() {
    seen_ = present();
    openAll();
    if (!open_.empty()) generation_++;
    looked_ = GetTickCount64();
  }

  ~WinInput() override { closeAll(); }

  void poll() override {
    const ULONGLONG now = GetTickCount64();
    if (now - looked_ < 1000) return;
    looked_ = now;
    std::vector<std::wstring> names = present();
    if (names == seen_) return;
    // Indexes shift when a device leaves, so everything is closed and opened again. A device another program holds is
    // skipped, and so tried again only at the next change.
    const bool had = !open_.empty();
    closeAll();
    seen_.swap(names);
    openAll();
    if (had || !open_.empty()) generation_++;
  }

  std::vector<std::string> devices() const override {
    std::vector<std::string> names;
    for (const auto& device : open_) names.push_back(device->name);
    return names;
  }

  unsigned generation() const override { return generation_; }

 private:
  void openAll() {
    for (size_t i = 0; i < seen_.size(); i++) {
      std::unique_ptr<Device> device(new Device());
      device->queue = &queue_;
      device->name = toUtf8(seen_[i].c_str());
      if (device->name.empty()) device->name = "MIDI device";
      if (midiInOpen(&device->handle, (UINT)i, reinterpret_cast<DWORD_PTR>(&received),
                     reinterpret_cast<DWORD_PTR>(device.get()), CALLBACK_FUNCTION) != MMSYSERR_NOERROR) {
        continue;
      }
      if (midiInStart(device->handle) != MMSYSERR_NOERROR) {
        close(std::move(device));
        continue;
      }
      open_.push_back(std::move(device));
    }
  }

  // Also for a device that has been unplugged: WinMM keeps its handle until it is closed here.
  static void close(std::unique_ptr<Device> device) {
    {
      std::lock_guard<std::mutex> lock(device->lock);
      device->queue = nullptr;
    }
    // not under the lock: these may wait for a callback to return
    midiInStop(device->handle);
    midiInReset(device->handle);
    // A handle that would not close may still call back: its Device is left in place for good.
    if (midiInClose(device->handle) != MMSYSERR_NOERROR) device.release();
  }

  void closeAll() {
    for (auto& device : open_) close(std::move(device));
    open_.clear();
  }

  std::vector<std::wstring> seen_;              // the list the open devices were opened from
  std::vector<std::unique_ptr<Device>> open_;   // the window's thread
  ULONGLONG looked_ = 0;
  unsigned generation_ = 0;
};

}  // namespace

std::unique_ptr<Input> openInput(void* platform) {
  (void)platform;
  return std::unique_ptr<Input>(new WinInput());
}

}  // namespace midi
}  // namespace tp
