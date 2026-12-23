// MIDI in on the Mac: CoreMIDI, one client and one input port, connected to every source there is (midi_in.h). Built with
// ARC. The client is made on the main thread, so CoreMIDI's notices of what came and went arrive there too; the bytes
// arrive on a thread of CoreMIDI's own.
#import <CoreMIDI/CoreMIDI.h>
#import <Foundation/Foundation.h>

#include <mutex>

#include "midi_in.h"

namespace tp {
namespace midi {
namespace {

// One connected source: its parser, and where its messages go. CoreMIDI does not promise that no packet is still on its
// way after a disconnect or a dispose, so these are never freed: letting go of one only takes its queue away, under the
// lock the reading thread holds. There is one per plugging in, so they cost next to nothing.
struct Source {
  std::mutex lock;
  session::MidiQueue* queue = nullptr;
  session::MidiParser parser;
  MIDIEndpointRef endpoint = 0;
  std::string name;
};

std::vector<std::unique_ptr<Source>>& everySource() {
  static std::vector<std::unique_ptr<Source>>* all = new std::vector<std::unique_ptr<Source>>();   // outlives exit too
  return *all;
}

void readPackets(const MIDIPacketList* list, void*, void* connection) {
  Source* source = static_cast<Source*>(connection);
  if (!source || !list) return;
  std::lock_guard<std::mutex> lock(source->lock);
  if (!source->queue) return;
  const MIDIPacket* packet = &list->packet[0];
  for (UInt32 i = 0; i < list->numPackets; i++) {
    for (UInt16 n = 0; n < packet->length; n++) {
      session::MidiMessage message;
      if (source->parser.feed(packet->data[n], &message)) source->queue->push(message);
    }
    packet = MIDIPacketNext(packet);
  }
}

std::string nameOf(MIDIEndpointRef endpoint) {
  CFStringRef text = nullptr;
  if (MIDIObjectGetStringProperty(endpoint, kMIDIPropertyDisplayName, &text) != noErr || !text) return "MIDI device";
  NSString* name = (__bridge_transfer NSString*)text;
  const char* utf = name.UTF8String;
  return utf ? std::string(utf) : std::string("MIDI device");
}

class MacInput : public Input {
 public:
  MacInput() {
    if (MIDIClientCreate(CFSTR("Thunder Perform"), &MacInput::changed, this, &client_) != noErr) {
      client_ = 0;
      return;
    }
    // The packet-list calls are deprecated since macOS 11 and still the ones every SDK has.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    if (MIDIInputPortCreate(client_, CFSTR("Thunder Perform in"), &readPackets, nullptr, &port_) != noErr) port_ = 0;
#pragma clang diagnostic pop
    connect();
  }

  ~MacInput() override {
    for (Source* source : open_) drop(source);
    open_.clear();
    if (port_) MIDIPortDispose(port_);
    if (client_) MIDIClientDispose(client_);
  }

  std::vector<std::string> devices() const override {
    std::vector<std::string> names;
    for (const Source* source : open_) names.push_back(source->name);
    return names;
  }

  unsigned generation() const override { return generation_; }

 private:
  static void changed(const MIDINotification*, void* self) { static_cast<MacInput*>(self)->connect(); }

  void drop(Source* source) {
    {   // first: from here on nothing of this source reaches the queue
      std::lock_guard<std::mutex> lock(source->lock);
      source->queue = nullptr;
    }
    MIDIPortDisconnectSource(port_, source->endpoint);
  }

  // Makes what is connected match what is there. Safe to call for any notice: with nothing new it does nothing.
  void connect() {
    if (!port_) return;
    std::vector<MIDIEndpointRef> present;
    const ItemCount count = MIDIGetNumberOfSources();
    for (ItemCount i = 0; i < count; i++) {
      const MIDIEndpointRef endpoint = MIDIGetSource(i);
      if (!endpoint) continue;
      SInt32 offline = 0;   // a device that is set up but not plugged in
      if (MIDIObjectGetIntegerProperty(endpoint, kMIDIPropertyOffline, &offline) == noErr && offline) continue;
      present.push_back(endpoint);
    }

    bool differs = false;
    std::vector<Source*> kept;
    for (Source* source : open_) {
      bool there = false;
      for (MIDIEndpointRef endpoint : present) there = there || endpoint == source->endpoint;
      if (there) {
        kept.push_back(source);
      } else {
        drop(source);
        differs = true;
      }
    }
    for (MIDIEndpointRef endpoint : present) {
      bool have = false;
      for (const Source* source : kept) have = have || source->endpoint == endpoint;
      if (have) continue;
      everySource().emplace_back(new Source());
      Source* source = everySource().back().get();
      source->queue = &queue_;
      source->endpoint = endpoint;
      source->name = nameOf(endpoint);
      if (MIDIPortConnectSource(port_, endpoint, source) != noErr) continue;
      kept.push_back(source);
      differs = true;
    }
    open_.swap(kept);
    if (differs) generation_++;
  }

  MIDIClientRef client_ = 0;
  MIDIPortRef port_ = 0;
  std::vector<Source*> open_;   // the main thread's
  unsigned generation_ = 0;
};

}  // namespace

std::unique_ptr<Input> openInput(void* platform) {
  (void)platform;
  return std::unique_ptr<Input>(new MacInput());
}

}  // namespace midi
}  // namespace tp
