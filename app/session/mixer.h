// The mixer's live state: per track volume, pan, mute, solo and crossfader side, plus the crossfader's position and
// its curve (decision 32). This is the one part of a set a person moves while the audio runs, so it is not kept in
// the set: the launcher reads the set on the audio thread, and a fader drag cannot stop and restart the audio the way
// a set swap does.
//
// Every value is an atomic, written by the control thread (the UI's faders and buttons) and read by whoever needs it:
// the crossfader's law and the mute/solo rule are computed here, so the UI and the engine agree on what a track's gain
// is. Nothing here allocates, locks or logs, so a later phase's audio thread may read it in the callback.
//
// The set is still the file. `load()` takes a set's mixer values in (a load, a swap), and `store()` writes them back
// into a set copy for saving or for an import's swap. Between those two, this object is the truth the UI draws.
#ifndef TP_SESSION_MIXER_H
#define TP_SESSION_MIXER_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>

#include "session.h"

namespace tp {
namespace session {

class MixerState {
 public:
  // The engine's mixer scale: 0 .. 255, with 224 as 0 dB (thunder-plus native/core/src/mix/mix.h). faderGain()
  // is the engine's own law, so a fader here sounds like the same fader in Thunder Plus.
  static constexpr int kUnityVolume = 224;
  static constexpr int kCentrePan = 128;
  static constexpr int kFaderSteps = 1000;   // the crossfader is stored in thousandths, so 0 .. 1000 is 0 .. 1

  MixerState() { reset(0); }

  // Everything a set says about its mixer, for a load or a set swap. The track count is the set's.
  void load(const Set& set) {
    const int n = std::min(kMaxTracks, std::max(0, set.trackCount()));
    reset(n);
    for (int t = 0; t < n; t++) {
      const Track& track = set.tracks[(size_t)t];
      volume_[(size_t)t].store(clampVolume(track.volume), std::memory_order_relaxed);
      pan_[(size_t)t].store(clampVolume(track.pan), std::memory_order_relaxed);
      mute_[(size_t)t].store(track.mute ? 1 : 0, std::memory_order_relaxed);
      solo_[(size_t)t].store(track.solo ? 1 : 0, std::memory_order_relaxed);
      assign_[(size_t)t].store((int)track.crossfader, std::memory_order_relaxed);
      for (int b = 0; b < 3; b++) setEq(t, b, track.eq[b]);
      setFilter(t, track.filter);
      for (int k = 0; k < 2; k++) setSend(t, k, track.sends[k]);
      setEcho(t, track.echo);
    }
    master_.store(clampVolume(set.masterVolume), std::memory_order_relaxed);
    crossfaderMilli_.store(toMilli(set.crossfader), std::memory_order_relaxed);
    curve_.store((int)set.crossfaderCurve, std::memory_order_relaxed);
  }

  // The mixer's values into a set (a copy, never the one the audio thread reads).
  void store(Set* set) const {
    if (!set) return;
    const int n = std::min(trackCount(), set->trackCount());
    for (int t = 0; t < n; t++) {
      Track& track = set->tracks[(size_t)t];
      track.volume = volume(t);
      track.pan = pan(t);
      track.mute = mute(t);
      track.solo = solo(t);
      track.crossfader = crossfaderAssign(t);
      for (int b = 0; b < 3; b++) track.eq[b] = eq(t, b);
      track.filter = filter(t);
      for (int k = 0; k < 2; k++) track.sends[k] = send(t, k);
      track.echo = echo(t);
    }
    set->masterVolume = masterVolume();
    set->crossfader = crossfader();
    set->crossfaderCurve = crossfaderCurve();
  }

  // The grid grew or shrank while it plays: the strips that stay keep their live values, new ones take the set's.
  void resize(const Set& set) {
    const int had = trackCount();
    const int n = std::min(kMaxTracks, std::max(0, set.trackCount()));
    for (int t = had; t < n; t++) {
      const Track& track = set.tracks[(size_t)t];
      volume_[(size_t)t].store(clampVolume(track.volume), std::memory_order_relaxed);
      pan_[(size_t)t].store(clampVolume(track.pan), std::memory_order_relaxed);
      mute_[(size_t)t].store(track.mute ? 1 : 0, std::memory_order_relaxed);
      solo_[(size_t)t].store(track.solo ? 1 : 0, std::memory_order_relaxed);
      assign_[(size_t)t].store((int)track.crossfader, std::memory_order_relaxed);
      for (int b = 0; b < 3; b++) setEq(t, b, track.eq[b]);
      setFilter(t, track.filter);
      for (int k = 0; k < 2; k++) setSend(t, k, track.sends[k]);
      setEcho(t, track.echo);
    }
    trackCount_.store(n, std::memory_order_release);
  }

  // A fresh mixer of `tracks` tracks, at the set's defaults.
  void reset(int tracks) {
    master_.store(kUnityVolume, std::memory_order_relaxed);
    trackCount_.store(std::min(kMaxTracks, std::max(0, tracks)), std::memory_order_relaxed);
    for (int t = 0; t < kMaxTracks; t++) {
      volume_[(size_t)t].store(kUnityVolume, std::memory_order_relaxed);
      pan_[(size_t)t].store(kCentrePan, std::memory_order_relaxed);
      mute_[(size_t)t].store(0, std::memory_order_relaxed);
      solo_[(size_t)t].store(0, std::memory_order_relaxed);
      assign_[(size_t)t].store((int)CrossfaderAssign::Off, std::memory_order_relaxed);
      for (auto& band : eq_[(size_t)t]) band.store(255, std::memory_order_relaxed);
      filter_[(size_t)t].store(0, std::memory_order_relaxed);
      for (auto& s : sends_[(size_t)t]) s.store(0, std::memory_order_relaxed);
      echo_[(size_t)t].store(1, std::memory_order_relaxed);
    }
    crossfaderMilli_.store(0, std::memory_order_relaxed);
    curve_.store((int)CrossfaderCurve::ConstantPower, std::memory_order_relaxed);
  }

  // ---- the control thread's writes: a fader, a button --------------------------------------------
  void setVolume(int track, int volume) {
    if (inRange(track)) volume_[(size_t)track].store(clampVolume(volume), std::memory_order_relaxed);
  }
  void setMasterVolume(int volume) { master_.store(clampVolume(volume), std::memory_order_relaxed); }
  void setEq(int track, int band, int value) {   // band: 0 low, 1 mid, 2 high
    if (track >= 0 && track < kMaxTracks && band >= 0 && band < 3)
      eq_[(size_t)track][(size_t)band].store(clampVolume(value), std::memory_order_relaxed);
  }
  void setFilter(int track, int value) {
    if (track >= 0 && track < kMaxTracks)
      filter_[(size_t)track].store(value < -1000 ? -1000 : value > 1000 ? 1000 : value, std::memory_order_relaxed);
  }
  void setSend(int track, int which, int value) {   // 0 delay, 1 reverb
    if (track >= 0 && track < kMaxTracks && which >= 0 && which < 2)
      sends_[(size_t)track][(size_t)which].store(clampVolume(value), std::memory_order_relaxed);
  }
  void setEcho(int track, int step) {
    if (track >= 0 && track < kMaxTracks) echo_[(size_t)track].store(step < 0 ? 0 : step > 3 ? 3 : step, std::memory_order_relaxed);
  }
  void setPan(int track, int pan) {
    if (inRange(track)) pan_[(size_t)track].store(clampVolume(pan), std::memory_order_relaxed);
  }
  void setMute(int track, bool on) {
    if (inRange(track)) mute_[(size_t)track].store(on ? 1 : 0, std::memory_order_relaxed);
  }
  void setSolo(int track, bool on) {
    if (inRange(track)) solo_[(size_t)track].store(on ? 1 : 0, std::memory_order_relaxed);
  }
  void setCrossfaderAssign(int track, CrossfaderAssign side) {
    if (inRange(track)) assign_[(size_t)track].store((int)side, std::memory_order_relaxed);
  }
  void setCrossfader(double position) {
    crossfaderMilli_.store(toMilli(position), std::memory_order_relaxed);
  }
  void setCrossfaderCurve(CrossfaderCurve curve) {
    curve_.store((int)curve, std::memory_order_relaxed);
  }

  // ---- any thread's reads ------------------------------------------------------------------------
  int trackCount() const { return trackCount_.load(std::memory_order_relaxed); }

  int volume(int track) const {
    return inRange(track) ? volume_[(size_t)track].load(std::memory_order_relaxed) : kUnityVolume;
  }
  int masterVolume() const { return master_.load(std::memory_order_relaxed); }
  int eq(int track, int band) const {
    return inRange(track) && band >= 0 && band < 3 ? eq_[(size_t)track][(size_t)band].load(std::memory_order_relaxed) : 255;
  }
  int send(int track, int which) const {
    return inRange(track) && which >= 0 && which < 2 ? sends_[(size_t)track][(size_t)which].load(std::memory_order_relaxed) : 0;
  }
  int echo(int track) const { return inRange(track) ? echo_[(size_t)track].load(std::memory_order_relaxed) : 1; }
  int filter(int track) const { return inRange(track) ? filter_[(size_t)track].load(std::memory_order_relaxed) : 0; }
  int pan(int track) const {
    return inRange(track) ? pan_[(size_t)track].load(std::memory_order_relaxed) : kCentrePan;
  }
  bool mute(int track) const { return inRange(track) && mute_[(size_t)track].load(std::memory_order_relaxed); }
  bool solo(int track) const { return inRange(track) && solo_[(size_t)track].load(std::memory_order_relaxed); }
  CrossfaderAssign crossfaderAssign(int track) const {
    const int v = inRange(track) ? assign_[(size_t)track].load(std::memory_order_relaxed) : 0;
    return v == 1 ? CrossfaderAssign::A : v == 2 ? CrossfaderAssign::B : CrossfaderAssign::Off;
  }
  double crossfader() const {
    return (double)crossfaderMilli_.load(std::memory_order_relaxed) / (double)kFaderSteps;
  }
  CrossfaderCurve crossfaderCurve() const {
    const int v = curve_.load(std::memory_order_relaxed);
    return v == 0 ? CrossfaderCurve::Smooth : v == 2 ? CrossfaderCurve::Sharp : CrossfaderCurve::ConstantPower;
  }

  // ---- the rules, in one place so the UI and the engine cannot disagree --------------------------
  // Any track's solo button is down: then only the soloed tracks are heard (a solo silences a mute, which is what a
  // mixer does and what a person expects when they press it to find a track).
  bool soloed() const {
    const int n = trackCount();
    for (int t = 0; t < n; t++) {
      if (solo_[(size_t)t].load(std::memory_order_relaxed)) return true;
    }
    return false;
  }

  // Is the track heard at all: not muted, and soloed when anything is soloed.
  bool audible(int track) const {
    if (!inRange(track)) return false;
    if (mute_[(size_t)track].load(std::memory_order_relaxed)) return false;
    if (!soloed()) return true;
    return solo_[(size_t)track].load(std::memory_order_relaxed) != 0;
  }

  // The crossfader's two gains at its position, for its curve (session::crossfaderGains).
  void gains(double* a, double* b) const { crossfaderGains(crossfader(), crossfaderCurve(), a, b); }

  // A fader's gain, the engine's track law: squared up to 0 dB at 224, then even dB up to +6 dB at 255.
  static double faderGain(double v) {
    const double c = v < 0.0 ? 0.0 : v > 255.0 ? 255.0 : v;
    if (c <= (double)kUnityVolume) return (c / (double)kUnityVolume) * (c / (double)kUnityVolume);
    return std::pow(10.0, (c - 224.0) / 31.0 * 6.0 / 20.0);
  }
  // The fader position that gives `gain` (faderGain's inverse, clamped to the fader's range): how a volume and a
  // crossfader side become the one value the engine's track fader takes.
  static double faderFor(double gain) {
    if (!(gain > 0.0)) return 0.0;
    if (gain <= 1.0) return (double)kUnityVolume * std::sqrt(gain);
    const double v = 224.0 + 31.0 * (20.0 * std::log10(gain)) / 6.0;
    return v > 255.0 ? 255.0 : v;
  }

  // The gain of one track: 0 when it is not heard, otherwise the volume fader (unity at 224) times the gain of the
  // crossfader side it is assigned to (a track assigned Off ignores the crossfader).
  double trackGain(int track) const {
    if (!audible(track)) return 0.0;
    double a = 1.0, b = 1.0;
    gains(&a, &b);
    const CrossfaderAssign side = crossfaderAssign(track);
    const double sideGain = side == CrossfaderAssign::A ? a : side == CrossfaderAssign::B ? b : 1.0;
    return faderGain((double)volume(track)) * sideGain;
  }

 private:
  bool inRange(int track) const { return track >= 0 && track < trackCount(); }

  static int clampVolume(int v) {
    const double snapped = std::floor((double)v + 0.5);   // a fader that was dragged can arrive as a float
    if (!std::isfinite(snapped)) return 0;
    return snapped < 0.0 ? 0 : snapped > 255.0 ? 255 : (int)snapped;
  }
  static int toMilli(double position) {
    // By value: std::min and std::max hand references to temporaries around, and MSVC's optimiser read one after its place
    // on the stack was used again (the crash in test_ui's step6: the window's size taken for an address).
    const double t = !std::isfinite(position) || position < 0.0 ? 0.0 : position > 1.0 ? 1.0 : position;
    return (int)std::lround(t * (double)kFaderSteps);
  }

  std::atomic<int> trackCount_{0};
  std::array<std::atomic<int>, kMaxTracks> volume_{};
  std::array<std::atomic<int>, kMaxTracks> pan_{};
  std::array<std::array<std::atomic<int>, 3>, kMaxTracks> eq_{};
  std::array<std::atomic<int>, kMaxTracks> filter_{};
  std::array<std::array<std::atomic<int>, 2>, kMaxTracks> sends_{};
  std::array<std::atomic<int>, kMaxTracks> echo_{};
  std::array<std::atomic<int>, kMaxTracks> mute_{};
  std::array<std::atomic<int>, kMaxTracks> solo_{};
  std::array<std::atomic<int>, kMaxTracks> assign_{};
  std::atomic<int> master_{kUnityVolume};
  std::atomic<int> crossfaderMilli_{0};
  std::atomic<int> curve_{(int)CrossfaderCurve::ConstantPower};
};

}  // namespace session
}  // namespace tp
#endif
