// The app's pad output: see perform.h for the contract. This is the one place a `PadEvent` becomes an engine call, and
// the engine's audio is rendered by the host's callback on the same frames (HostCore::setPadRender).
//
// The engine is the live host of the engine submodule (thunder-plus/native/core/include/thunder/live.h,
// thunder_live_*). A clip is a pad: the launcher's clip index is the pad index, so `thunder_live_note_on_x(track, clip, frame)`
// is exactly the event: a mono note at the pad's own pitch, with the engine's chop shape when a legato launch starts
// inside the clip. The mixer band's faders are the engine's own track strips (sendMixer). Nothing here resamples, re-times or re-orders an event: the launcher already
// decided the frame, and the engine takes a host frame.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iterator>
#include <filesystem>
#include <utility>
#include <thread>

#include "audiofile.h"
#include "stretch.h"
#include "perform.h"
#include "cue.h"
#include "thunder/live.h"

namespace tp {
namespace perform {
namespace {

// The longest the control thread waits for the audio side to adopt a pads publish (waitPadsAdopted). Two quanta at
// 48 kHz are 5.3 ms; this leaves room for a device with a large block.
constexpr int kAdoptWaitMs = 10;

#if defined(__ANDROID__)
constexpr uint64_t kPadBytes = 768ull << 20;    // about 35 minutes of stereo at 48 kHz
#else
constexpr uint64_t kPadBytes = 2047ull << 20;   // the engine's ceiling is 2 GB
#endif

// What a pad is made from, so an edit does not read every file again: the file as it is on disk and the gain.
std::string padKey(const std::string& path, const session::Clip& clip) {
  std::error_code ec;
  const auto size = std::filesystem::file_size(path, ec);
  if (ec) return std::string();
  const auto when = std::filesystem::last_write_time(path, ec).time_since_epoch().count();
  std::string marks;
  if (clip.warped()) {
    marks = clip.keepPitch ? "|p" : "|s";
    for (const session::WarpMarker& m : clip.warp) marks += "," + std::to_string((long long)m.frame) + ":" + std::to_string(m.beat);
  }
  return path + "|" + std::to_string((unsigned long long)size) + "|" + std::to_string((long long)when) + "|" + std::to_string(clip.gainDb) + "|" +
         std::to_string((long long)clip.start) + "|" + std::to_string((long long)clip.end) + marks;
}

// A stem clip's layers are one more thing the pad is made from. Empty when it has none, or a file of theirs is gone.
std::string stemKeyOf(const std::string& setFolder, const session::Clip& clip) {
  std::string out;
  if (!clip.fromSong()) return out;
  for (const session::StemLayer& l : clip.layers) {
    const std::string path = session::resolveSetPath(setFolder, l.file);
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) return std::string();
    out += "|" + std::to_string(l.id) + ":" + path + ":" + std::to_string((unsigned long long)size) + ":" + std::to_string(l.scale);
  }
  return out;
}

// How long a layer's level and cuts take to move.
constexpr double kStemRampMs = 10.0;

// Where the EQ's bands meet.
constexpr double kLowHz = 250.0, kMidHz = 800.0, kHighHz = 2500.0;

constexpr double kPadRootNote = 48.0;   // the note that plays a pad as recorded (live.h, thunder_live_note_on)
constexpr double kNoEndSecs = 3600.0;   // a legato start in a pad whose length is not known: it runs to the pad's end

// A clip's pad is the engine's pad: this is the one number, and it is the engine's (live.h, THUNDER_LIVE_PADS).
static_assert(kEnginePads == THUNDER_LIVE_PADS, "a clip's pad index must be an engine pad");

}  // namespace

// A file's samples to a pad's.
void prepareSamples(const session::Clip& clip, std::vector<float>* left, std::vector<float>* right, bool warp) {
  // Only the clip's part of the file becomes the pad, so its length, its loop and its beats are the pad's own. An edge
  // cut inside the sound gets a fade too short to hear as one: without it every pass would click.
  const int64_t have = (int64_t)left->size();
  const int64_t from = std::min(clip.start, have), to = std::max(from, std::min(clip.regionEnd(), have));
  if (from > 0 || to < have) {
    for (std::vector<float>* side : {left, right}) {
      if (side->empty()) continue;
      side->erase(side->begin() + (std::ptrdiff_t)to, side->end());
      side->erase(side->begin(), side->begin() + (std::ptrdiff_t)from);
      const size_t n = side->size();
      const size_t in = from > 0 ? std::min<size_t>(32, n / 2) : 0, out = to < have ? std::min<size_t>(96, n / 2) : 0;
      for (size_t k = 0; k < in; k++) (*side)[k] *= (float)k / (float)in;
      for (size_t k = 0; k < out; k++) (*side)[n - 1 - k] *= (float)k / (float)out;
    }
  }
  if (warp && clip.warped()) session::warpSamples(left, right, clip.warpPoints(), clip.loop);
  // The clip's own gain goes into its samples here, once. A mono file also gets +3 dB: the engine pans a mono voice
  // with an equal-power law (-3 dB in each side at the centre), and a clip has to play at its file's level whether
  // that file is mono or stereo.
  const double gain = std::pow(10.0, clip.gainDb / 20.0) * (right->empty() ? std::sqrt(2.0) : 1.0);
  if (gain != 1.0) {
    for (float& v : *left) v = (float)(v * gain);
    for (float& v : *right) v = (float)(v * gain);
  }
}

EnginePads::EnginePads(HostCore& host) : host_(host) {
  for (int i = 0; i < kEnginePads; i++)
    for (int id = 0; id < session::kStemIds; id++) {
      stemLevel_[i][id].store(1.0f, std::memory_order_relaxed);
      stemLow_[i][id].store(0.0f, std::memory_order_relaxed);
      stemHigh_[i][id].store(0.0f, std::memory_order_relaxed);
    }
}

EnginePads::~EnginePads() {
  workshop_->stop.store(true, std::memory_order_release); close(); }

bool EnginePads::open(int sampleRate, std::string* error) {
  const int rate = sampleRate > 0 ? sampleRate : 48000;
  if (live_) {
    if (rate == rate_) return true;
    if (error) *error = "the pad engine runs at " + std::to_string(rate_) + " Hz: stop the audio before another rate";
    return false;
  }
  thunder_live_opts o;
  std::memset(&o, 0, sizeof o);
  o.size = (uint32_t)sizeof o;
  o.sample_rate = (double)rate;
  o.max_block = kMaxBlock;
  // Room for a whole set's samples (32-bit float in memory): the engine's own default is a phone song's.
  o.max_pad_bytes = padBudget_ ? padBudget_ : kPadBytes;
  o.flags = THUNDER_LIVE_F_EFFECTS;   // the track effects (the EQ and the filter); no MIDI, no master chain
  if (wantLevels_) o.flags |= THUNDER_LIVE_F_METERS;   // ... and their levels can be watched
  char why[256];
  why[0] = 0;
  thunder_live* made = thunder_live_create(&o, why, sizeof why);
  if (!made) {
    if (error) *error = why[0] ? why : "the engine did not start";
    return false;
  }
  // The engine's own buffers: sized here, so renderPads() never allocates (it is the device callback).
  left_.assign((size_t)kMaxBlock, 0.0f);
  right_.assign((size_t)kMaxBlock, 0.0f);
  std::memset(hasAudio_, 0, sizeof hasAudio_);
  for (std::string& key : padKey_) key.clear();
  for (auto& ids : layerIds_) ids.clear();
  for (std::string& why : stemNote_) why.clear();
  for (std::string& why : noRoom_) why.clear();
  std::memset(shown_, 0, sizeof shown_);
  for (int i = 0; i < kEnginePads; i++) {
    padScale_[i].store(1.0, std::memory_order_relaxed);
    padTried_[i] = 1.0;
  }
  for (auto& n : padFrames_) n.store(0, std::memory_order_relaxed);
  loaded_ = 0;
  for (SentStrip& s : sent_) s = SentStrip();
  sentMaster_ = -1.0;
  snapMixer_.store(true, std::memory_order_release);
  live_ = made;
  rate_ = rate;
  // Every track gets the same eight slots, once, while nobody else sends the engine commands yet: a plan goes through the
  // command ring, whose one producer is the audio thread from the next line on. All dry: until a knob moves they pass the
  // sound untouched, sample for sample.
  static const char slots[] =
      "[{\"type\":\"filter\",\"mix\":0},{\"type\":\"filter\",\"mix\":0},{\"type\":\"filter\",\"mix\":0},"
      "{\"type\":\"filter\",\"mix\":0},{\"type\":\"filter\",\"mix\":0},{\"type\":\"filter\",\"mix\":0},"
      "{\"type\":\"sdelay\",\"mix\":0},{\"type\":\"lverb\",\"mix\":0}]";
  hasEq_ = true;
  for (int t = 0; t < session::kMaxTracks; t++) {
    hasEq_ = hasEq_ && thunder_live_fx_plan(made, t, (const uint8_t*)slots, sizeof slots - 1, 120.0) == THUNDER_LIVE_OK &&
             thunder_live_fx_commit(made, t, THUNDER_LIVE_NOW) == THUNDER_LIVE_OK;
    echoSecs_[t] = 0.0;
    for (int k = 0; k < kKnobs; k++) {
      eqNow_[t][k] = k < 3 ? 1.0f : 0.0f;
      eqSent_[t][k] = true;   // flat is what the plan says already
    }
  }
  // The level out of every track's effects (decision 73). A command too, so it is sent here, before the audio thread is
  // the ring's producer. Refused: there are no track levels, and nothing else changes.
  levels_ = false;
  std::fill(std::begin(peaks_), std::end(peaks_), 0.0f);
  // Asked for even while they are not wanted (a set opened during SPEED TEST): the audio thread then turns them off.
  if (wantLevels_) levels_ = sendWatch(made, true);
  watching_.store(levels_, std::memory_order_release);
  host_.setPadRender(this);   // the callback renders it from its next block on
  return true;
}

void EnginePads::close() {
  host_.setPadRender(nullptr);   // the caller guarantees the audio is stopped (see perform.h)
  if (live_) thunder_live_destroy(live_);
  live_ = nullptr;
  rate_ = 0;
  left_.clear();
  right_.clear();
  // The engine took its pads with it: the next open() has an empty pool, so loadPads() starts from nothing.
  std::memset(hasAudio_, 0, sizeof hasAudio_);
  for (std::string& key : padKey_) key.clear();
  for (std::string& path : failedPath_) path.clear();
  for (auto& ids : layerIds_) ids.clear();
  loaded_ = 0;
  levels_ = false;
  watching_.store(false, std::memory_order_release);
  std::fill(std::begin(peaks_), std::end(peaks_), 0.0f);
}

bool EnginePads::sendWatch(thunder_live* L, bool on) {
  thunder_live_meters_spec watch;
  std::memset(&watch, 0, sizeof watch);
  watch.size = (uint32_t)sizeof watch;
  watch.kinds = on ? THUNDER_LIVE_MK_FXLVL : 0u;   // a replacement state: what is left out is switched off
  watch.fx_tracks = 0xffffffffull;
  return thunder_live_meters_set(L, &watch) == THUNDER_LIVE_OK;
}

void EnginePads::setStemFader(int clip, int id, const session::StemFader& f) {
  if (clip < 0 || clip >= kEnginePads || id < 0 || id >= session::kStemIds) return;
  // NaN takes the low end.
  const auto held = [](double v, double top) { return (float)(v > 0.0 ? std::min(v, top) : 0.0); };
  stemLevel_[clip][id].store(held(f.level, session::kMaxStemLevel), std::memory_order_relaxed);
  stemLow_[clip][id].store(held(f.lowCutHz, session::kMaxStemCutHz), std::memory_order_relaxed);
  stemHigh_[clip][id].store(held(f.highCutHz, session::kMaxStemCutHz), std::memory_order_relaxed);
  stemDirty_[clip].store(true, std::memory_order_release);
}

session::StemFader EnginePads::stemFader(int clip, int id) const {
  session::StemFader f;
  if (clip < 0 || clip >= kEnginePads || id < 0 || id >= session::kStemIds) return f;
  f.level = stemLevel_[clip][id].load(std::memory_order_relaxed);
  f.lowCutHz = stemLow_[clip][id].load(std::memory_order_relaxed);
  f.highCutHz = stemHigh_[clip][id].load(std::memory_order_relaxed);
  return f;
}

void EnginePads::sendStems(int pad) {
  stemDirty_[pad].exchange(false, std::memory_order_acq_rel);   // first: a value set meanwhile is sent next time
  if (!live_) return;
  for (size_t k = 0; k < layerIds_[pad].size(); k++) {
    const session::StemFader f = stemFader(pad, layerIds_[pad][k]);
    thunder_live_pad_layer(live_, pad, (int)k, f.level, f.lowCutHz, f.highCutHz, kStemRampMs);
  }
}

void EnginePads::followStems() {
  if (!live_) return;
  for (int i = 0; i < kEnginePads; i++)
    if (!layerIds_[i].empty() && stemDirty_[i].load(std::memory_order_acquire)) sendStems(i);
}

bool EnginePads::readLayers(const session::Clip& clip, const std::string& setFolder, bool warp,
                            std::vector<std::vector<float>>* audio, int* rate, std::string* error) {
  session::Clip part = clip;
  part.gainDb = 0.0;   // the gain goes into the layers' scales
  audio->clear();
  size_t length = 0;
  for (const session::StemLayer& l : clip.layers) {
    std::vector<float> left, right;
    session::AudioFileInfo info;
    if (!session::readAudioSamples(session::resolveSetPath(setFolder, l.file), &left, &right, &info, error)) return false;
    if (right.size() != left.size() || (!audio->empty() && (left.size() != length || info.rate != *rate))) {
      *error = clip.name + ": its stems do not fit together";
      return false;
    }
    length = left.size();
    *rate = info.rate;
    prepareSamples(part, &left, &right, warp);
    audio->push_back(std::move(left));
    audio->push_back(std::move(right));
  }
  return !audio->empty() && !audio->front().empty();
}

// A layer to 16 bits with a scale of its own. One nothing was done to comes out as its file's very samples; one that the
// warp or the stretcher took past full scale is scaled down rather than clipped. `left` and `right` are emptied.
void EnginePads::packLayer(const session::Clip& clip, size_t layer, std::vector<float>* left, std::vector<float>* right, Layers* out) {
  const double gain = std::pow(10.0, clip.gainDb / 20.0);
  float peak = 0.0f;
  for (const std::vector<float>* side : {left, right})
    for (float v : *side) peak = std::max(peak, std::fabs(v));
  const double down = peak > 32767.0f / 32768.0f && std::isfinite(peak) ? (double)peak * 32768.0 / 32767.0 : 1.0;
  for (std::vector<float>* from : {left, right}) {
    std::vector<int16_t> to(from->size());
    for (size_t i = 0; i < from->size(); i++) {
      const double v = std::isfinite((*from)[i]) ? (double)(*from)[i] / down * 32768.0 : 0.0;
      to[i] = (int16_t)std::lround(std::max(-32768.0, std::min(32767.0, v)));
    }
    std::vector<float>().swap(*from);
    out->audio.push_back(std::move(to));
  }
  out->scale.push_back((float)std::min(1e6, clip.layers[layer].scale * gain * down / 32768.0));
  out->ids.push_back(clip.layers[layer].id);
}

std::unique_ptr<EnginePads::Layers> EnginePads::packLayers(const session::Clip& clip,
                                                           std::vector<std::vector<float>>* audio, int rate) {
  auto out = std::make_unique<Layers>();
  out->frames = (int64_t)audio->front().size();
  out->rate = rate;
  for (size_t k = 0; k < clip.layers.size(); k++) packLayer(clip, k, &(*audio)[2 * k], &(*audio)[2 * k + 1], out.get());
  return out;
}

std::unique_ptr<EnginePads::Layers> EnginePads::readPacked(const session::Clip& clip, const std::string& setFolder,
                                                           std::string* error, const std::atomic<bool>* stop) {
  auto out = std::make_unique<Layers>();
  for (size_t k = 0; k < clip.layers.size(); k++) {
    if (stop && stop->load(std::memory_order_acquire)) return nullptr;
    session::Clip one = clip;
    one.layers = {clip.layers[k]};
    std::vector<std::vector<float>> audio;
    int rate = 0;
    if (!readLayers(one, setFolder, true, &audio, &rate, error)) return nullptr;
    if (k && ((int64_t)audio.front().size() != out->frames || rate != out->rate)) {
      *error = clip.name + ": its stems do not fit together";
      return nullptr;
    }
    out->frames = (int64_t)audio.front().size();
    out->rate = rate;
    packLayer(clip, k, &audio[0], &audio[1], out.get());
  }
  return out->ids.empty() ? nullptr : std::move(out);
}

bool EnginePads::prepareLayers(int pad, const session::Clip& clip, const std::string& setFolder) {
  if (!live_ || pad < 0 || pad >= kEnginePads) return true;
  const std::string stems = stemKeyOf(setFolder, clip);
  std::string key = padKey(session::resolveSetPath(setFolder, clip.audio), clip);
  if (stems.empty() || key.empty()) return true;   // loadPads() says what is wrong
  key += stems;
  if (hasAudio_[pad] && padKey_[pad] == key) return true;
  std::lock_guard<std::mutex> hold(workshop_->lock);
  if (workshop_->ready == key) return true;
  if (workshop_->preparing.load(std::memory_order_acquire)) return false;
  workshop_->wanted = key;   // only now: another job asking meanwhile does not unwant the read under way
  workshop_->ready.clear();
  workshop_->prepared.reset();
  workshop_->preparing.store(true, std::memory_order_release);
  std::thread([clip, setFolder, key, shop = workshop_] {
    std::string why;
    std::unique_ptr<Layers> made;
    try {
      made = readPacked(clip, setFolder, &why, &shop->stop);
    } catch (const std::bad_alloc&) {
    }
    std::lock_guard<std::mutex> done(shop->lock);
    if (shop->wanted == key) {
      shop->prepared = std::move(made);
      shop->ready = key;
    }
    shop->preparing.store(false, std::memory_order_release);
  }).detach();
  return false;
}

void EnginePads::dropPrepared() {
  std::lock_guard<std::mutex> hold(workshop_->lock);
  workshop_->wanted.clear();
  workshop_->ready.clear();
  workshop_->prepared.reset();
}

int EnginePads::publish() {
  const int rc = thunder_live_pads_publish(live_);
  if (rc == THUNDER_LIVE_OK)
    for (int i = 0; i < kEnginePads; i++) shown_[i] = hasAudio_[i];
  return rc;
}

int EnginePads::takeLayers(int pad, std::unique_ptr<Layers> layers) {
  thunder_live_layers l;
  std::memset(&l, 0, sizeof l);
  l.size = (uint32_t)sizeof l;
  l.n_layers = (int32_t)layers->scale.size();
  l.frames = layers->frames;
  l.rate = (double)layers->rate;
  for (int k = 0; k < l.n_layers && k < THUNDER_LIVE_MAX_LAYERS; k++) {
    l.l[k] = layers->audio[(size_t)(2 * k)].data();
    l.r[k] = layers->audio[(size_t)(2 * k + 1)].data();
    l.scale[k] = layers->scale[(size_t)k];
  }
  thunder_live_collect(live_);   // what was retired and is silent no longer counts against this one
  // No copy: the engine reads these and gives them back when nothing plays them.
  const int rc = thunder_live_pad_layers_take(live_, pad, &l, [](void* p) { delete static_cast<Layers*>(p); }, layers.get());
  if (rc != THUNDER_LIVE_OK) return rc;
  layerIds_[pad] = layers.release()->ids;
  sendStems(pad);   // a new pad is at unity
  return rc;
}

bool EnginePads::loadPads(const session::Set& set, const std::string& setFolder, std::string* error,
                          const std::function<bool(int)>& busy) {
  // A UI thread: this reads each clip's file and hands its samples to the engine. The engine's pads are staged by
  // control calls and adopted by the audio side as one snapshot, so this may run while a song or a pad plays; nothing
  // here touches the engine's command ring (the audio thread's one producer of it).
  if (error) error->clear();
  thunder_live* L = live_;
  if (!L) {
    if (error) *error = "the pad engine is not open";
    return false;
  }
  bool ok = true;
  auto fail = [&](const std::string& why) {
    if (ok) {
      ok = false;
      if (error) *error = why;
    }
  };

  const int clips = (int)set.clips.size();
  // A pad this set no longer has would keep the previous set's audio: remove it (0 frames is how the engine removes one).
  for (int i = clips; i < kEnginePads; i++) {
    if (!hasAudio_[i]) continue;
    thunder_live_pad_set(L, i, nullptr, nullptr, 0, 1.0);
    hasAudio_[i] = false;
    padKey_[i].clear();
    layerIds_[i].clear();
    stemNote_[i].clear();
  }
  // A clip past the engine's 256 pads cannot be heard at all: say which one, rather than loading the ones before it and
  // leaving that clip to launch into silence.
  if (clips > kEnginePads) {
    fail("clip " + std::to_string(kEnginePads) + " and after: the engine has " + std::to_string(kEnginePads) +
         " pads (0 .. " + std::to_string(kEnginePads - 1) + "), so this clip cannot be heard");
  }
  loaded_ = 0;
  const auto drop = [this, L](int pad) {
    thunder_live_pad_set(L, pad, nullptr, nullptr, 0, 1.0);
    hasAudio_[pad] = shown_[pad] = false;
    padKey_[pad].clear();
    layerIds_[pad].clear();
    stemNote_[pad].clear();
  };
  // Records what pad i has just been given.
  const auto took = [this, &set](int i, const std::string& path, const std::string& key) {
    const session::Clip& clip = set.clips[(size_t)i];
    padFrames_[i].store(clip.lengthFrames(rate_), std::memory_order_relaxed);
    padScale_[i].store(1.0, std::memory_order_release);   // as recorded, until stretchFor()'s are in
    padTried_[i] = clip.warped() ? 0.0 : 1.0;   // a warped clip is stretched even at its own tempo: its pitch wavers until then
    hasAudio_[i] = true;
    shown_[i] = false;
    padPath_[i] = path;
    padKey_[i] = key;
  };
  // What clip `j`'s pad is made from as the set has it now ("" when it cannot be read), and its file.
  const auto keyOf = [&set, &setFolder](int j, std::string* file) {
    const session::Clip& clip = set.clips[(size_t)j];
    *file = session::resolveSetPath(setFolder, clip.audio);
    std::string key = clip.audio.empty() ? std::string() : padKey(*file, clip);
    if (!key.empty()) key += stemKeyOf(setFolder, clip);
    return key;
  };
  // There is no room for clip i: what a person can do about it.
  const auto full = [this, &set, &busy, clips](int i) {
    std::string next = "Clear a pad, then import it again";
    for (int j = 0; j < clips && j < kEnginePads; j++)
      if (j != i && layered(j) && busy && busy(j)) next = "Stop " + set.clips[(size_t)j].name + ", then import it again";
    return "there is no room for it. " + next;
  };
  const auto oneFile = [&set](int j) { return set.clips[(size_t)j].name + ": there is no room for its stems, so it plays as one file"; };
  // The clip's one file as pad i. A stem pad in the way that the audio side has not been shown gives up its layers at
  // once (one that it has been shown: makeRoom, below, before anything is loaded).
  std::function<bool(int, const std::string&, const std::string&, std::string*)> plain;
  plain = [&](int i, const std::string& path, const std::string& key, std::string* why) {
    const session::Clip& clip = set.clips[(size_t)i];
    std::vector<float> left, right;
    session::AudioFileInfo info;
    if (!session::readAudioSamples(path, &left, &right, &info, why)) {
      if (why->empty()) *why = clip.audio + ": the samples did not load";
      return false;
    }
    prepareSamples(clip, &left, &right);
    const auto give = [&] {
      return thunder_live_pad_set(L, i, left.data(), right.empty() ? nullptr : right.data(), (int64_t)left.size(),
                                  (double)info.rate);
    };
    int rc = give();
    while (rc == THUNDER_LIVE_E_LIMIT) {
      const auto spare = [&](int j) { return layered(j) && !shown_[j] && !(busy && busy(j)); };
      int other = -1;
      for (int j = kEnginePads - 1; other < 0 && j >= 0; j--)
        if (j != i && spare(j)) other = j;
      if (other < 0) break;
      std::string file;
      const std::string whole = other < clips ? keyOf(other, &file) : std::string();
      const bool kept = !whole.empty() && whole == padKey_[other];
      drop(other);
      thunder_live_collect(L);
      if (kept) {
        std::string trouble;
        if (plain(other, file, whole, &trouble)) stemNote_[other] = oneFile(other);
        else failedPath_[other] = file;
      }
      rc = give();
    }
    if (rc == THUNDER_LIVE_E_LIMIT) {
      noRoom_[i] = full(i);
      *why = clip.name + " cannot play: " + noRoom_[i];
      return false;
    }
    if (rc != THUNDER_LIVE_OK) {
      *why = clip.audio + ": the engine refused the pad (" + std::to_string(rc) + ")";
      return false;
    }
    layerIds_[i].clear();
    took(i, path, key);
    return true;
  };
  // Room for the plain sounds that are coming, from stem pads the audio side holds: only while it runs, since nothing is
  // freed otherwise, and only when that is enough. One snapshot goes out first, the old pads less those, with nothing
  // of this load in it; they come back as one file once their layers are free.
  const auto makeRoom = [&] {
    if (!host_.running()) return;
    // A clip's frames as a pad, and the bytes of its one file.
    const auto frames = [&](int j, uint64_t* whole) {
      const session::Clip& clip = set.clips[(size_t)j];
      session::AudioFileInfo info;
      std::string why;
      if (clip.audio.empty() || !session::readAudioFileInfo(session::resolveSetPath(setFolder, clip.audio), &info, &why)) return *whole = 0;
      const int64_t end = clip.end > 0 ? std::min<int64_t>(clip.end, info.frames) : info.frames;
      const uint64_t n = (uint64_t)std::max<int64_t>(0, end - clip.start);
      *whole = n * (info.channels > 1 ? 8u : 4u);
      return n;
    };
    uint64_t need = 0;
    std::string file;
    for (int i = 0; i < clips && i < kEnginePads; i++) {
      if (set.clips[(size_t)i].audio.empty() || !stemKeyOf(setFolder, set.clips[(size_t)i]).empty()) continue;
      if (hasAudio_[i] && keyOf(i, &file) == padKey_[i]) continue;
      uint64_t bytes = 0;
      frames(i, &bytes);
      need += bytes;
    }
    if (!need) return;
    thunder_live_stats stats;
    std::memset(&stats, 0, sizeof stats);
    stats.size = (uint32_t)sizeof stats;
    // What was cleared while the audio was off is freed as soon as it runs: two blocks as a rule, a voice's tail longer.
    const auto freed = [&] {
      for (int i = 0; i < 20; i++) {
        thunder_live_collect(L);
        if (thunder_live_stats_get(L, &stats) != THUNDER_LIVE_OK) return false;
        if (!stats.pad_bytes_retired) return true;
        waitPadsAdopted();
      }
      return true;
    };
    if (!freed()) return;
    uint64_t room = stats.pad_budget > stats.pad_bytes_held ? stats.pad_budget - stats.pad_bytes_held : 0;
    std::vector<std::pair<int, bool>> give;   // the pad, and whether it stays on as one file
    for (int j = std::min(clips, kEnginePads) - 1; j >= 0 && need > room; j--) {
      if (!layered(j) || !shown_[j] || (busy && busy(j))) continue;
      uint64_t bytes = 0;
      const uint64_t held = frames(j, &bytes) * 4u * (uint64_t)layerIds_[j].size();
      const std::string key = keyOf(j, &file);
      const bool kept = !key.empty() && key == padKey_[j];
      const uint64_t gain = kept ? (held > bytes ? held - bytes : 0) : held;
      if (!gain) continue;
      room += gain;
      give.push_back({j, kept});
    }
    if (give.empty() || need > room) return;
    for (const auto& g : give) drop(g.first);
    publish();
    freed();
    for (const auto& g : give) {
      if (!g.second) continue;
      std::string trouble;
      const std::string key = keyOf(g.first, &file);
      if (plain(g.first, file, key, &trouble)) stemNote_[g.first] = oneFile(g.first);
      else failedPath_[g.first] = file;
    }
  };
  for (int i = 0; i < clips && i < kEnginePads; i++) failedPath_[i].clear(), noRoom_[i].clear();
  makeRoom();
  // Every clip that is one file first, then the stem clips: a clip's plain sound comes before any clip's stems.
  std::vector<int> order;
  for (const bool stemmed : {false, true})
    for (int i = 0; i < clips && i < kEnginePads; i++)
      if (!stemKeyOf(setFolder, set.clips[(size_t)i]).empty() == stemmed) order.push_back(i);
  for (const int i : order) {
    const session::Clip& clip = set.clips[(size_t)i];
    if (clip.audio.empty()) {
      // No file (a clip typed by hand, or an import that never happened): its pad must not keep an older clip's audio.
      if (hasAudio_[i]) {
        thunder_live_pad_set(L, i, nullptr, nullptr, 0, 1.0);
        hasAudio_[i] = shown_[i] = false;
        padKey_[i].clear();
        layerIds_[i].clear();
        stemNote_[i].clear();
      }
      continue;
    }
    const std::string path = session::resolveSetPath(setFolder, clip.audio);
    const std::string stems = stemKeyOf(setFolder, clip);
    std::string key = padKey(path, clip);
    if (!key.empty()) key += stems;
    if (hasAudio_[i] && !key.empty() && key == padKey_[i] &&
        (clip.stretched() || padScale(i) == 1.0)) {   // already this file at this gain
      padFrames_[i].store(clip.lengthFrames(rate_), std::memory_order_relaxed);
      loaded_++;
      if (!stemNote_[i].empty()) fail(stemNote_[i]);
      continue;
    }
    stemNote_[i].clear();
    std::string stemless;
    if (!stems.empty()) {   // one layered pad; when that cannot be, the plain clip below
      std::unique_ptr<Layers> made;
      {
        std::lock_guard<std::mutex> hold(workshop_->lock);
        if (workshop_->ready == key) made = std::move(workshop_->prepared);
      }
      std::string why;
      if (!made) made = readPacked(clip, setFolder, &why);
      if (made) {
        const int rc = takeLayers(i, std::move(made));
        if (rc == THUNDER_LIVE_OK) {
          took(i, path, key);
          loaded_++;
          continue;
        }
        why = rc == THUNDER_LIVE_E_LIMIT ? std::string("there is no room for its stems")
                                         : "the engine refused its stems (" + std::to_string(rc) + ")";
      }
      stemless = clip.name + ": " + why + ", so it plays as one file";
    }
    std::string why;
    if (!plain(i, path, key, &why)) {
      // What the engine still holds of this very file plays on: the pad is not dead.
      if (holds(i, path)) loaded_++;
      else failedPath_[i] = path;
      fail(why);
      continue;
    }
    if (!stemless.empty()) {   // said only now that it does play
      stemNote_[i] = stemless;
      fail(stemless);
    }
    loaded_++;
  }
  {
    std::lock_guard<std::mutex> hold(workshop_->lock);
    if (!workshop_->preparing.load(std::memory_order_acquire)) workshop_->prepared.reset(), workshop_->ready.clear();
  }
  // One snapshot for the whole set: the audio side adopts it at the top of a quantum, so nothing half-loaded is heard.
  const int rc = publish();
  if (rc != THUNDER_LIVE_OK) fail("the engine refused the pads snapshot (" + std::to_string(rc) + ")");
  return ok;
}

void EnginePads::stretchFor(const session::Set& set, const std::string& setFolder, double bpm) {
  if (!live_ || !(bpm > 0.0) || workshop_->busy.load(std::memory_order_acquire)) return;
  struct Job {
    int pad;
    session::Clip clip;
    std::string path, key;
    double scale;
    bool layered;
  };
  std::vector<Job> jobs;
  for (int i = 0; i < (int)set.clips.size() && i < kEnginePads; i++) {
    const session::Clip& clip = set.clips[(size_t)i];
    if (!hasAudio_[i] || !clip.stretched() || !set.clipInUse(i)) continue;
    const double scale = clip.bpm / bpm;
    if (std::fabs(scale - padTried_[i]) <= 1e-6 * scale) continue;
    padTried_[i] = scale;
    jobs.push_back({i, clip, session::resolveSetPath(setFolder, clip.audio), padKey_[i], scale, layered(i)});
  }
  if (jobs.empty()) return;
  workshop_->busy.store(true, std::memory_order_release);
  std::thread([jobs = std::move(jobs), shop = workshop_, setFolder] {
    for (const Job& job : jobs) {
      if (shop->stop.load(std::memory_order_acquire)) break;
      Made made;
      made.pad = job.pad;
      made.key = job.key;
      if (job.layered) {
        // Every layer through one stretcher, so they stay in step with each other.
        std::vector<std::vector<float>> audio;
        int rate = 0;
        std::string why;
        if (!readLayers(job.clip, setFolder, false, &audio, &rate, &why)) continue;
        const std::vector<session::WarpPoint> warp = job.clip.warpPoints();
        const int64_t frames = (int64_t)audio.front().size();
        const int64_t want = (int64_t)std::llround((double)frames * job.scale);
        session::Clip part = job.clip;   // at their real levels from here, so that the guide is their sum
        for (size_t k = 0; k < part.layers.size(); k++) {
          for (size_t c = 2 * k; c < 2 * k + 2; c++)
            for (float& v : audio[c]) v *= (float)part.layers[k].scale;
          part.layers[k].scale = 1.0;
        }
        if (!session::stretchLayers(&audio, rate, want, job.clip.loop, &warp)) {
          made.failed = job.clip.name;
          std::lock_guard<std::mutex> hold(shop->lock);
          shop->made.push_back(std::move(made));
          continue;
        }
        made.scale = (double)want / (double)frames;
        made.layers = packLayers(part, &audio, rate);
        made.failed = job.clip.name;   // for the engine's refusal
        std::lock_guard<std::mutex> hold(shop->lock);
        shop->made.push_back(std::move(made));
        continue;
      }
      session::AudioFileInfo info;
      std::string why;
      if (!session::readAudioSamples(job.path, &made.left, &made.right, &info, &why)) continue;
      prepareSamples(job.clip, &made.left, &made.right, false);
      const std::vector<session::WarpPoint> warp = job.clip.warpPoints();
      const int64_t frames = (int64_t)made.left.size();
      const int64_t want = (int64_t)std::llround((double)frames * job.scale);
      if (frames < 1 || !session::stretchSamples(&made.left, &made.right, info.rate, want, job.clip.loop, &warp)) continue;
      made.rate = info.rate;
      made.scale = (double)want / (double)frames;
      std::lock_guard<std::mutex> hold(shop->lock);
      shop->made.push_back(std::move(made));
    }
    shop->busy.store(false, std::memory_order_release);
  }).detach();
}

bool EnginePads::takeStretched(const std::function<void(int)>& ready) {
  const bool more = workshop_->busy.load(std::memory_order_acquire);
  std::vector<Made> made;
  {
    std::lock_guard<std::mutex> hold(workshop_->lock);
    made.swap(workshop_->made);
  }
  std::vector<const Made*> in;
  for (Made& m : made) {
    if (!live_ || !hasAudio_[m.pad] || padKey_[m.pad] != m.key) continue;   // another file, part or gain by now
    if (!m.layers && !m.failed.empty()) {
      stretchNote_ = m.failed + ": its stems could not be stretched, so they follow the tempo by speed";
      continue;
    }
    const bool stems = m.layers != nullptr;
    const int rc = m.layers ? takeLayers(m.pad, std::move(m.layers))
                            : thunder_live_pad_set(live_, m.pad, m.left.data(), m.right.empty() ? nullptr : m.right.data(),
                                                   (int64_t)m.left.size(), (double)m.rate);
    if (rc == THUNDER_LIVE_OK) in.push_back(&m);
    else if (stems)
      stretchNote_ = m.failed + ": no room for its stretched stems, so they follow the tempo by speed";
  }
  if (in.empty()) return more;
  publish();
  // The scale goes with the samples. A clip launched between the two would start at the wrong speed; the resync that
  // `ready` asks for puts that right within a block or two.
  waitPadsAdopted();
  for (const Made* m : in) {
    padScale_[m->pad].store(m->scale, std::memory_order_release);
    if (ready) ready(m->pad);
  }
  return more;
}

void EnginePads::followEq(double bpm) {
  if (!live_ || !hasEq_ || !mixer_) return;
  // One engine filter module: mode (0 low-pass, 1 high-pass, 3 notch), slope (0: 12 dB, 1: 24), cutoff, resonance, how much.
  auto send = [&](int track, int slot, double mode, double slope, double hz, double res, double mix) {
    const double v[9] = {mode, slope, std::min(hz, 0.44 * (double)rate_), res, 0.0, 0.0, 4.0, 0.0, mix};
    return thunder_live_fx_values(live_, track, slot, THUNDER_LIVE_FXV_MOD, v, 9, THUNDER_LIVE_NOW) == THUNDER_LIVE_OK;
  };
  const int tracks = std::min(mixer_->trackCount(), (int)session::kMaxTracks);
  for (int t = 0; t < tracks; t++) {
    for (int k = 0; k < kKnobs; k++) {
      const float knob = k < 3 ? (float)mixer_->eq(t, k) / 255.0f : k == 3 ? (float)mixer_->filter(t) / 1000.0f
                                                                            : (float)mixer_->send(t, k - 4) / 255.0f;
      const float want = k == 3 ? knob : knob * knob;
      if (k == 4 && bpm > 0.0) {   // the delay's longest is 2 s: a longer step is halved, so it stays on the grid
        double secs = session::kEchoBeats[mixer_->echo(t)] * 60.0 / bpm;
        while (secs > 2.0) secs *= 0.5;
        if (secs != echoSecs_[t] && (want > 0.0f || eqNow_[t][k] > 0.0f)) eqSent_[t][k] = false;
        echoSecs_[t] = secs;
      }
      float& now = eqNow_[t][k];
      if (want == now && eqSent_[t][k]) continue;
      // Half of the way each frame, so a kill is a few short steps and not one click.
      if (want != now) now = std::fabs(want - now) < 0.004f ? want : now + (want - now) * 0.5f;
      eqSent_[t][k] = false;
      bool ok = true;
      if (k == 1) {
        ok = send(t, 4, 3.0, 0.0, kMidHz, 0.0, 1.0 - now);
      } else if (k == 0 || k == 2) {
        // Two gentle filters in a row, each doing half: together they take a band out steeply, and part way neither can
        // cancel against its own dry sound, as one steep filter would.
        const double mix = 1.0 - std::sqrt((double)now);
        for (int i = 0; i < 2; i++)
          ok = send(t, (k == 0 ? 0 : 2) + i, k == 0 ? 1.0 : 0.0, 0.0, k == 0 ? kLowHz : kHighHz, 0.0, mix) && ok;
      } else if (k >= 4) {
        // Up to half wet the delay leaves the dry sound as it is and is added to it: a send, on the track itself. The
        // reverb's own law takes a little of the dry away (2.4 dB at the top here). Both are after the EQ and before the
        // fader, and ring on when the clip stops.
        const double mix = (k == 4 ? 0.5 : 0.45) * (double)now;
        const double delay[8] = {0.0, 0.0, echoSecs_[t], 0.5, 1.0, 180.0, 6000.0, mix};   // time, feedback, ping-pong, its own cuts
        const double reverb[5] = {0.6, 0.6, 0.5, 0.02, mix};                              // size, decay, tone, pre-delay
        ok = thunder_live_fx_values(live_, t, k == 4 ? 6 : 7, THUNDER_LIVE_FXV_MOD, k == 4 ? delay : reverb, k == 4 ? 8 : 5,
                                    THUNDER_LIVE_NOW) == THUNDER_LIVE_OK;
      } else {
        const double f = std::fabs((double)now);
        const double hz = now < 0.0f ? 20000.0 * std::pow(80.0 / 20000.0, f) : 20.0 * std::pow(8000.0 / 20.0, f);
        ok = send(t, 5, now < 0.0f ? 0.0 : 1.0, 1.0, hz, 0.25, std::min(1.0, f / 0.05));
      }
      eqSent_[t][k] = ok;
      if (!ok) return;   // the ring (16) is full: the rest goes out with the next frame
    }
  }
}

void EnginePads::collect() {
  if (!live_) return;
  thunder_live_collect(live_);
  drainEvents();
}

void EnginePads::dropTrackPeaks() {
  if (live_) drainEvents();
  std::fill(std::begin(peaks_), std::end(peaks_), 0.0f);
  rewatch_.store(true, std::memory_order_release);
}

void EnginePads::drainEvents() {
  // Everything in the ring, of every kind: nothing but the levels is read, and a ring left full loses the newest. The
  // passes are bounded: the ring's 1024 records are under 16 buffers, and the audio thread adds while this reads.
  alignas(8) uint8_t buf[4096];
  for (int pass = 0; pass < 32; pass++) {
    const int bytes = thunder_live_poll(live_, buf, (int)sizeof buf);
    if (bytes <= 0) return;
    for (int at = 0; at + (int)sizeof(thunder_live_ev_head) <= bytes;) {
      thunder_live_ev_head head;
      std::memcpy(&head, buf + at, sizeof head);
      if (head.bytes == 0) break;
      if (head.type == THUNDER_LIVE_EV_FXLVL) {
        thunder_live_ev_fxlvl e;
        std::memcpy(&e, buf + at, sizeof e);
        // The last of the eight slots is the end of the track's chain (see the plan in open()).
        if (e.track >= 0 && e.track < session::kMaxTracks && (e.slots & 0x80u) && e.lvl[7] > peaks_[e.track]) peaks_[e.track] = e.lvl[7];
      }
      at += head.bytes;
    }
  }
}

void EnginePads::waitPadsAdopted() {
  thunder_live* L = live_;
  if (!L) return;
  thunder_live_stats s;
  std::memset(&s, 0, sizeof s);
  s.size = (uint32_t)sizeof s;
  if (thunder_live_stats_get(L, &s) != THUNDER_LIVE_OK) return;
  const uint64_t want = s.quanta + 2;   // one quantum may already have been in flight when the pads were published
  for (int i = 0; i < kAdoptWaitMs; i++) {
    if (s.quanta >= want) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (thunder_live_stats_get(L, &s) != THUNDER_LIVE_OK) return;
  }
}

void EnginePads::padEvent(const PadEvent& event) {
  // The device callback. One command into the engine's ring: no parse, no buffer, no lock, no wait.
  thunder_live* L = live_;
  if (!L) {
    refused_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const bool stop = event.kind == session::Launcher::EventKind::Stop;
  int rc = THUNDER_LIVE_OK;
  if (stop) {
    rc = thunder_live_stop_track(L, event.track, event.frame);
  } else {
    // A mono note (flags 0) at the pad's recorded pitch and full level: the track's previous clip gives way on this frame.
    thunder_live_note_x x;
    std::memset(&x, 0, sizeof x);
    // Samples made for another tempo are `scale` times as long as the clip: it plays them that much faster, and a place
    // in the clip is that much further into them.
    const double scale = event.clip >= 0 && event.clip < kEnginePads ? padScale(event.clip) : 1.0;
    const double rate = event.rate * scale;
    if (event.offset > 0 && event.clip >= 0 && event.clip < kEnginePads) {
      // A start inside the clip: `offset` is in the device's frames, the engine takes seconds of the pad and where to end.
      const int64_t length = padFrames_[event.clip].load(std::memory_order_relaxed);
      const double rest = length > event.offset ? (double)(length - event.offset) / (double)rate_ : kNoEndSecs;
      x.has = THUNDER_LIVE_NX_CHOP;
      x.ofs_sec = (double)event.offset / (double)rate_ * scale;
      x.dur_sec = rest * scale;
    }
    // The speed is the note's pitch: 12 semitones up is twice as fast.
    const double note = rate == 1.0 ? kPadRootNote : std::min(127.0, std::max(0.0, kPadRootNote + 12.0 * std::log2(rate)));
    rc = thunder_live_note_on_x(L, event.track, event.clip, note, 1.0, -1, -1, 0, event.frame, &x);
  }
  if (rc == THUNDER_LIVE_OK) {
    (stop ? stops_ : starts_).fetch_add(1, std::memory_order_relaxed);
  } else {
    // E_ARG: a track outside 0 .. 31, a clip that is not a pad (0 .. 255), a frame above 2^62. E_BUSY: the ring is
    // full. Both change nothing in the engine, and both are counted here rather than dropped in silence.
    refused_.fetch_add(1, std::memory_order_relaxed);
  }
}

void EnginePads::allPadsStopped() {
  // The control thread, with the transport stopped or the set swapped: whatever the engine has sounding must stop.
  // The engine's command ring has one producer and here it is the audio thread (padEvent), so a running audio thread
  // is asked with a flag and stops the engine at its next block. With the audio stopped this thread is the only caller.
  stopAll_.store(true, std::memory_order_release);
  snapMixer_.store(true, std::memory_order_release);   // nothing sounds after this: the next values need no fade
  if (host_.running()) return;
  if (live_ && thunder_live_stop(live_, THUNDER_LIVE_NOW) != THUNDER_LIVE_OK) {
    refused_.fetch_add(1, std::memory_order_relaxed);
  }
  stopAll_.store(false, std::memory_order_release);
}

void EnginePads::sendMixer(thunder_live* L) {
  // The device callback. The app's rules (mute, solo, the crossfader's law) are MixerState's; what reaches the engine is
  // one volume, one pan and one mute per track, and only when it changed. A full ring leaves `sent_` as it was, so the
  // value goes out with a later block. The engine smooths a change itself (its 12 ms fader law) unless this is a snap.
  if (!mixer_) return;
  const double ramp = snapMixer_.exchange(false, std::memory_order_acq_rel) ? 0.0 : -1.0;
  const auto now = THUNDER_LIVE_NOW;
  const int tracks = std::min({mixer_->trackCount(), (int)session::kMaxTracks, (int)THUNDER_LIVE_TRACKS});
  double a = 1.0, b = 1.0;
  mixer_->gains(&a, &b);
  for (int t = 0; t < tracks; t++) {
    SentStrip& s = sent_[t];
    const session::CrossfaderAssign side = mixer_->crossfaderAssign(t);
    const double sideGain = side == session::CrossfaderAssign::A ? a : side == session::CrossfaderAssign::B ? b : 1.0;
    const double volume = session::MixerState::faderFor(session::MixerState::faderGain(mixer_->volume(t)) * sideGain);
    const int pan = mixer_->pan(t);
    const int mute = mixer_->audible(t) ? 0 : 1;
    if (volume != s.volume && thunder_live_mix_set(L, t, THUNDER_LIVE_MIX_VOL, volume, ramp, now) == THUNDER_LIVE_OK) s.volume = volume;
    if (pan != s.pan && thunder_live_mix_set(L, t, THUNDER_LIVE_MIX_PAN, pan, ramp, now) == THUNDER_LIVE_OK) s.pan = pan;
    if (mute != s.mute && thunder_live_mix_set(L, t, THUNDER_LIVE_MIX_MUTE, mute, ramp, now) == THUNDER_LIVE_OK) s.mute = mute;
  }
  // The engine's master fader is (v / 255) ^ 2 with 0 dB at the top; the set's has 0 dB at 224, so above that it is 0 dB.
  const double master = 255.0 * std::sqrt(std::min(1.0, session::MixerState::faderGain(mixer_->masterVolume())));
  if (master != sentMaster_ && thunder_live_mix_set(L, THUNDER_LIVE_MASTER, THUNDER_LIVE_MIX_VOL, master, ramp, now) == THUNDER_LIVE_OK) sentMaster_ = master;
}

void EnginePads::renderPads(int64_t blockStart, int frames, float* left, float* right) {
  // The device callback. `blockStart` is the host frame of `left[0]`, the same timeline the events name. The engine
  // writes, so it renders into its own buffers and the result is added: the host's block already holds the test core.
  thunder_live* L = live_;
  if (!L || frames <= 0) return;
  if (stopAll_.exchange(false, std::memory_order_acq_rel)) thunder_live_stop(L, THUNDER_LIVE_NOW);
  sendMixer(L);
  // Off, and on again below: the engine then forgets the peaks of the window it was in.
  if (rewatch_.exchange(false, std::memory_order_acq_rel) && watching_.load(std::memory_order_relaxed)) {
    if (sendWatch(L, false)) watching_.store(false, std::memory_order_release);
    else rewatch_.store(true, std::memory_order_release);
  }
  const bool watch = watchWanted_.load(std::memory_order_acquire);
  if (wantLevels_ && watch != watching_.load(std::memory_order_relaxed) && sendWatch(L, watch))
    watching_.store(watch, std::memory_order_release);
  for (int done = 0; done < frames;) {
    const int n = std::min(frames - done, kMaxBlock);
    thunder_live_process(L, left_.data(), right_.data(), n, blockStart + done, 0);
    for (int i = 0; i < n; i++) {
      left[done + i] += left_[(size_t)i];
      right[done + i] += right_[(size_t)i];
    }
    done += n;
  }
}

}  // namespace perform
}  // namespace tp
