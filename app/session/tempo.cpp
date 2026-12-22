#include "tempo.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>

namespace tp {
namespace session {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMinBpm = 60.0;
constexpr double kMaxBpm = 200.0;
constexpr double kShortSeconds = 4.5;   // below this the file is taken to be a loop and its envelope is repeated

using Complex = std::complex<float>;
constexpr unsigned kTurn = 4096;

// In-place radix-2 FFT; the size must be a power of two.
void fft(std::vector<Complex>& a, const std::vector<Complex>& twiddle) {
  const size_t n = a.size();
  for (size_t i = 1, j = 0; i < n; i++) {
    size_t bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j |= bit;
    if (i < j) std::swap(a[i], a[j]);
  }
  for (size_t len = 2; len <= n; len <<= 1) {
    const size_t step = n / len;
    for (size_t i = 0; i < n; i += len) {
      for (size_t k = 0; k < len / 2; k++) {
        const Complex u = a[i + k];
        const Complex w = twiddle[k * step];
        const Complex x = a[i + k + len / 2];
        const Complex v(x.real() * w.real() - x.imag() * w.imag(), x.real() * w.imag() + x.imag() * w.real());
        a[i + k] = u + v;
        a[i + k + len / 2] = u - v;
      }
    }
  }
}

std::vector<Complex> makeTwiddles(size_t n) {
  std::vector<Complex> t(n / 2);
  for (size_t k = 0; k < n / 2; k++) {
    const double ang = -2.0 * kPi * (double)k / (double)n;
    t[k] = Complex((float)std::cos(ang), (float)std::sin(ang));
  }
  return t;
}

float cleanSample(float x) { return std::isfinite(x) ? (std::min)((std::max)(x, -1.0e6f), 1.0e6f) : 0.0f; }

// The onset envelope. Entry t belongs to the time (t - lead) * hop samples (the centre of its window).
struct Envelope {
  std::vector<float> all;   // every band, what tempo and beats are read from
  std::vector<float> low;   // the kick's band only, for the downbeat guess
  std::vector<float> mid;   // the snare's, which speaks against a downbeat
  int hop = 0;
  int window = 0;
  int lead = 0;
};

// Takes the slow-moving level out of a flux curve, so a busy passage does not outweigh a sparse one.
void adaptiveThreshold(std::vector<float>& v, int half) {
  const int n = (int)v.size();
  std::vector<double> sum((size_t)n + 1, 0.0);
  for (int i = 0; i < n; i++) sum[(size_t)i + 1] = sum[(size_t)i] + v[(size_t)i];
  std::vector<float> out((size_t)n, 0.0f);
  for (int i = 0; i < n; i++) {
    const int a = (std::max)(0, i - half), b = (std::min)(n, i + half + 1);
    const float mean = (float)((sum[(size_t)b] - sum[(size_t)a]) / (double)(2 * half + 1));
    out[(size_t)i] = (std::max)(0.0f, v[(size_t)i] - 1.1f * mean);
  }
  v.swap(out);
}

Envelope onsetEnvelope(const float* mono, int64_t frames, int rate, float peak) {
  Envelope e;
  int n = 256;
  while (n < (int)(rate * 0.018)) n <<= 1;
  e.window = n;
  e.hop = (std::max)(1, (int)std::lround(rate * 0.0058));
  e.lead = n / e.hop + 2;
  const int64_t count = frames / e.hop + 1 + e.lead;

  const std::vector<Complex> twiddle = makeTwiddles((size_t)n);
  std::vector<float> hann((size_t)n);
  for (int i = 0; i < n; i++) hann[(size_t)i] = (float)(0.5 - 0.5 * std::cos(2.0 * kPi * i / n));

  const int bins = n / 2;
  const double binHz = (double)rate / n;
  std::vector<int> band((size_t)bins);
  int bandSize[3] = {0, 0, 0};
  for (int k = 0; k < bins; k++) {
    const double hz = k * binHz;
    band[(size_t)k] = hz < 180.0 ? 0 : (hz < 2500.0 ? 1 : 2);
    bandSize[band[(size_t)k]]++;
  }

  std::vector<float> flux[3];
  for (auto& f : flux) f.assign((size_t)count, 0.0f);
  std::vector<float> prev((size_t)bins, 0.0f), mag((size_t)bins, 0.0f);
  std::vector<Complex> buf((size_t)n);
  const float scale = 1.0f / peak;
  const float gain = 400.0f / (float)n;   // a full-scale tone lands near 100 before the log

  // Two frames go through each transform, one as the real part and one as the imaginary part: the input is real, so
  // the two spectra come apart again, and a long file is analysed in half the time.
  auto sample = [&](int64_t t, int i) {
    const int64_t at = (t - e.lead) * e.hop - n / 2 + i;
    return (at >= 0 && at < frames) ? cleanSample(mono[at]) * scale * hann[(size_t)i] : 0.0f;
  };
  std::vector<float> magB((size_t)bins, 0.0f);
  auto addFlux = [&](int64_t t) {
    for (int k = 0; k < bins; k++) {
      // Compare with the loudest of the neighbouring bins a moment ago, so a wobbling pitch is not an onset.
      float was = prev[(size_t)k];
      if (k > 0) was = (std::max)(was, prev[(size_t)k - 1]);
      if (k + 1 < bins) was = (std::max)(was, prev[(size_t)k + 1]);
      const float rise = mag[(size_t)k] - was;
      if (rise > 0.05f) flux[band[(size_t)k]][(size_t)t] += rise;
    }
    prev.swap(mag);
  };
  for (int64_t t = 0; t < count; t += 2) {
    for (int i = 0; i < n; i++) buf[(size_t)i] = Complex(sample(t, i), t + 1 < count ? sample(t + 1, i) : 0.0f);
    fft(buf, twiddle);
    for (int k = 0; k < bins; k++) {
      const Complex x = buf[(size_t)k], y = std::conj(buf[(size_t)((n - k) % n)]);
      const Complex a = x + y, b = x - y;   // twice each frame's spectrum
      mag[(size_t)k] = std::log1p(0.5f * gain * std::sqrt(std::norm(a)));
      magB[(size_t)k] = std::log1p(0.5f * gain * std::sqrt(std::norm(b)));
    }
    addFlux(t);
    mag.swap(magB);
    if (t + 1 < count) addFlux(t + 1);
    mag.swap(magB);
  }

  const float weight[3] = {1.6f, 1.0f, 0.6f};
  const int half = (int)(0.12 * rate / e.hop);
  e.all.assign((size_t)count, 0.0f);
  for (int b = 0; b < 3; b++) {
    if (bandSize[b] == 0) continue;
    for (auto& v : flux[b]) v /= (float)bandSize[b];
    adaptiveThreshold(flux[b], half);
    for (size_t t = 0; t < (size_t)count; t++) e.all[t] += weight[b] * flux[b][t];
  }
  e.low.swap(flux[0]);
  e.mid.swap(flux[1]);
  return e;
}

// Autocorrelation of the envelope (mean removed), normalised so lag 0 is 1.
std::vector<float> autocorrelate(const std::vector<float>& x) {
  const size_t t = x.size();
  size_t n = 1;
  while (n < 2 * t) n <<= 1;
  double mean = 0.0;
  for (float v : x) mean += v;
  mean /= (double)t;
  std::vector<Complex> a(n, Complex(0.0f, 0.0f));
  for (size_t i = 0; i < t; i++) a[i] = Complex((float)(x[i] - mean), 0.0f);
  const std::vector<Complex> tw = makeTwiddles(n);
  fft(a, tw);
  for (auto& v : a) v = Complex(std::norm(v), 0.0f);
  fft(a, tw);   // the power spectrum is real and even, so a second forward transform inverts it (up to scale)
  std::vector<float> r(t, 0.0f);
  const double r0 = a[0].real() / (double)t;
  if (r0 <= 0.0) return r;
  // Divided by the overlap (with a floor, so the few products at very long lags cannot run wild).
  for (size_t l = 0; l < t; l++) r[l] = (float)(a[l].real() / (double)(std::max)(t - l, t / 4 + 1) / r0);
  return r;
}

// The best autocorrelation within a small window round `lag`.
float peakNear(const std::vector<float>& r, double lag, double slack) {
  const int a = (std::max)(1, (int)std::floor(lag - slack));
  const int b = (std::min)((int)r.size() - 1, (int)std::ceil(lag + slack));
  float best = 0.0f;
  for (int i = a; i <= b; i++) best = (std::max)(best, r[(size_t)i]);
  return best;
}

// How well a beat of `period` envelope frames explains the autocorrelation: the beat and its multiples (bar
// structure).
double combScore(const std::vector<float>& r, double period, bool fast) {
  double sum = 0.0, weight = 0.0;
  const int mult[5] = {1, 2, 3, 4, 8};
  const double w[5] = {1.0, 0.9, 0.4, 0.9, 0.6};
  for (int i = 0; i < 5; i++) {
    const double lag = period * mult[i];
    if (lag > 0.8 * (double)r.size()) break;
    sum += w[i] * peakNear(r, lag, 1.0 + 0.004 * lag);
    weight += w[i];
  }
  if (weight <= 0.0) return 0.0;
  // For a fast reading (over 100 BPM): a lag that only every other multiple supports is half a beat, and the pulse is
  // really twice as long. Slow readings are left alone, since a broken beat often repeats only every two of them.
  const double here = peakNear(r, period, 1.0 + 0.004 * period);
  const double twice = 2.0 * period < 0.8 * (double)r.size() ? peakNear(r, 2.0 * period, 1.0 + 0.008 * period) : here;
  const double missing = twice > 0.0 ? (std::min)(1.0, 0.6 + here / twice) : 1.0;
  return fast ? sum / weight * missing : sum / weight;
}

// Dance music sits round 125; the pull is mild so the autocorrelation decides whenever it can.
double tempoPrior(double bpm) {
  const double oct = std::log2(bpm / 125.0) / 0.8;
  return std::exp(-0.5 * oct * oct);
}

// The envelope's non-zero entries, for the Fourier sums below.
struct Sparse {
  std::vector<int> at;
  std::vector<float> value;
  double total = 0.0;
};

Sparse sparsify(const std::vector<float>& x) {
  float top = 0.0f;
  for (float v : x) top = (std::max)(top, v);
  Sparse s;
  for (size_t i = 0; i < x.size(); i++) {
    if (x[i] > 0.04f * top) {
      s.at.push_back((int)i);
      s.value.push_back(x[i]);
      s.total += x[i];
    }
  }
  return s;
}

// The strength of a pulse train of `period` in the envelope: the Fourier sum at its rate and harmonics. Unlike the
// autocorrelation this is sharp, so it pins the period down over a long file. 0 .. 1.
double pulseStrength(const Sparse& s, double period) {
  if (s.total <= 0.0) return 0.0;
  static const double w[4] = {1.0, 0.8, 0.5, 0.7};
  // A table of one turn: the refinement below calls this hundreds of times over a long file.
  static const std::vector<Complex> turn = [] {
    std::vector<Complex> t(kTurn);
    for (unsigned k = 0; k < kTurn; k++) {
      const double a = 2.0 * kPi * k / kTurn;
      t[k] = Complex((float)std::cos(a), (float)std::sin(a));
    }
    return t;
  }();
  float re[4] = {0, 0, 0, 0}, im[4] = {0, 0, 0, 0};
  const double perFrame = 1.0 / period;
  const size_t count = s.at.size();
  for (size_t i = 0; i < count; i++) {
    const double turns = perFrame * s.at[i];
    const unsigned phase = (unsigned)((turns - (double)(long long)turns) * kTurn + 0.5);
    for (unsigned h = 0; h < 4; h++) {
      const Complex c = turn[(phase * (h + 1)) & (kTurn - 1)];
      re[h] += s.value[i] * c.real();
      im[h] += s.value[i] * c.imag();
    }
  }
  double out = 0.0, weight = 0.0;
  for (int h = 0; h < 4; h++) {
    out += w[h] * std::sqrt((double)re[h] * re[h] + (double)im[h] * im[h]) / s.total;
    weight += w[h];
  }
  return out / weight;
}

double refinePeriod(const Sparse& s, double period, size_t length) {
  double best = period, bestScore = pulseStrength(s, period);
  const double beats = (double)length / period;
  double step = (std::max)(0.03 / (std::max)(beats, 4.0), 0.0001);
  double span = 0.02;
  for (int pass = 0; pass < 2; pass++) {
    const double centre = best;
    const int n = (int)std::ceil(span / step);
    for (int i = -n; i <= n; i++) {
      const double p = centre * (1.0 + step * i);
      const double v = pulseStrength(s, p);
      if (v > bestScore) { bestScore = v; best = p; }
    }
    span = step;
    step /= 8.0;
  }
  return best;
}

// Beat tracking by dynamic programming: each beat wants a strong onset and a gap close to `period` from the last.
std::vector<int> trackBeats(const std::vector<float>& x, double period) {
  const int n = (int)x.size();
  double mean = 0.0, sq = 0.0;
  for (float v : x) { mean += v; sq += (double)v * v; }
  mean /= n;
  const double dev = std::sqrt((std::max)(1e-20, sq / n - mean * mean));
  const int lo = (std::max)(1, (int)std::floor(period * 0.7));
  const int hi = (std::max)(lo, (int)std::ceil(period * 1.4));
  std::vector<double> penalty((size_t)(hi - lo + 1));
  for (int d = lo; d <= hi; d++) {
    const double l = std::log((double)d / period);
    penalty[(size_t)(d - lo)] = 150.0 * l * l;
  }
  std::vector<double> score((size_t)n);
  std::vector<int> back((size_t)n, -1);
  for (int t = 0; t < n; t++) {
    double best = 0.0;   // starting a new chain costs nothing
    for (int d = lo; d <= hi && d <= t; d++) {
      const double v = score[(size_t)(t - d)] - penalty[(size_t)(d - lo)];
      if (v > best) { best = v; back[(size_t)t] = t - d; }
    }
    score[(size_t)t] = x[(size_t)t] / dev + best;
  }
  int end = n - 1;
  for (int t = (std::max)(0, n - hi); t < n; t++)
    if (score[(size_t)t] > score[(size_t)end]) end = t;
  std::vector<int> beats;
  for (int t = end; t >= 0; t = back[(size_t)t]) beats.push_back(t);
  std::reverse(beats.begin(), beats.end());
  return beats;
}

// Moves a rough onset time to where the sound actually jumps, within 25 ms. `rise` says how big the jump is (0 when
// there is nothing there).
int64_t snapToAttack(const float* mono, int64_t frames, int rate, float peak, int64_t at, float* rise) {
  const int64_t reach = (int64_t)(0.025 * rate);
  const int64_t span = (std::max)((int64_t)4, (int64_t)(0.003 * rate));
  const int64_t a = (std::max)((int64_t)0, at - reach) - span;
  const int64_t b = (std::min)(frames, at + reach) + span;
  *rise = 0.0f;
  if (b <= a) return at;
  std::vector<double> sum((size_t)(b - a) + 1, 0.0);
  for (int64_t i = a; i < b; i++) {
    const double v = (i >= 0 && i < frames) ? (double)cleanSample(mono[i]) / peak : 0.0;
    sum[(size_t)(i - a) + 1] = sum[(size_t)(i - a)] + v * v;
  }
  double best = 0.0;
  int64_t bestAt = at;
  for (int64_t i = a + span; i + span <= b; i++) {
    const size_t k = (size_t)(i - a);
    const double after = (sum[k + (size_t)span] - sum[k]) / (double)span;
    const double before = (sum[k] - sum[k - (size_t)span]) / (double)span;
    const double d = after - before;
    if (d > best) { best = d; bestAt = i; }
  }
  if (best < 1e-4) return at;
  *rise = (float)std::sqrt(best);
  // The largest jump can be a little way into the sound; walk back to its first audible sample.
  const int64_t from = (std::max)((int64_t)0, bestAt - span);
  const double floor = 0.1 * std::sqrt(best);
  for (int64_t i = from; i < (std::min)(frames, bestAt + span); i++)
    if (std::fabs(cleanSample(mono[i])) / peak > floor) return i;
  return bestAt;
}

struct LineFit {
  double start = 0.0;    // frame of beat 0
  double period = 0.0;   // frames per beat
  double rms = 0.0;      // of the beats that were kept, as a fraction of the period
  double kept = 0.0;     // share of beats on the line
  bool ok = false;
};

// Fits a straight line to (beat number, frame), dropping the beats that do not belong to it.
LineFit fitLine(const std::vector<int64_t>& beats, const std::vector<float>& weight, double period) {
  LineFit f;
  const size_t n = beats.size();
  if (n < 3) return f;
  std::vector<double> index(n, 0.0);
  for (size_t i = 1; i < n; i++)
    index[i] = index[i - 1] + (double)std::llround((double)(beats[i] - beats[i - 1]) / period);
  std::vector<double> w(weight.begin(), weight.end());
  double a = (double)beats[0], b = period;
  for (int pass = 0; pass < 4; pass++) {
    double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (size_t i = 0; i < n; i++) {
      sw += w[i]; sx += w[i] * index[i]; sy += w[i] * (double)beats[i];
      sxx += w[i] * index[i] * index[i]; sxy += w[i] * index[i] * (double)beats[i];
    }
    const double det = sw * sxx - sx * sx;
    if (det <= 1e-9) return f;
    b = (sw * sxy - sx * sy) / det;
    a = (sy - b * sx) / sw;
    const double limit = period * (pass == 0 ? 0.12 : 0.05);
    for (size_t i = 0; i < n; i++)
      w[i] = std::fabs((double)beats[i] - (a + b * index[i])) < limit ? (double)weight[i] : 0.0;
  }
  double sq = 0.0;
  size_t used = 0;
  for (size_t i = 0; i < n; i++) {
    if (w[i] <= 0.0) continue;
    const double r = (double)beats[i] - (a + b * index[i]);
    sq += r * r;
    used++;
  }
  if (used < 3 || b <= 0.0) return f;
  f.start = a;
  f.period = b;
  f.rms = std::sqrt(sq / (double)used) / b;
  f.kept = (double)used / (double)n;
  f.ok = true;
  return f;
}

// The average onset strength on a grid of beats that passes through `at` (all in file frames).
double gridStrength(const Envelope& env, double at, double beat, int64_t frames) {
  double sum = 0.0;
  int count = 0;
  for (double f = at - std::floor(at / beat) * beat; f < (double)frames; f += beat) {
    const long long t = (long long)(f / env.hop) + env.lead;
    float v = 0.0f;
    for (long long k = t - 4; k <= t + 2; k++)
      if (k >= 0 && k < (long long)env.all.size()) v = (std::max)(v, env.all[(size_t)k]);
    sum += v;
    count++;
  }
  return count > 0 ? sum / count : 0.0;
}

// A slow reading of fast music puts the snare between its beats, where a real backbeat has it on them. True when the
// snare's band hits mostly on a place with no kick, half a beat from a place that has one.
bool snareBetweenBeats(const Envelope& env, double period) {
  const int steps = (int)period;
  const int n = (int)env.all.size();
  auto mean = [&](const std::vector<float>& v, double phase) {
    double sum = 0.0;
    int count = 0;
    for (double f = phase; f < (double)n; f += period) {
      const int t = (int)f;
      float top = 0.0f;
      for (int k = t - 2; k <= t + 2; k++)
        if (k >= 0 && k < n) top = (std::max)(top, v[(size_t)k]);
      sum += top;
      count++;
    }
    return count > 0 ? sum / count : 0.0;
  };
  // The kick shows in the middle band too, so the snare is where the middle stands out over the low end.
  double snare = 0.0, mostSnare = 0.0, mostLow = 0.0;
  for (int i = 0; i < steps; i++) {
    const double low = mean(env.low, i);
    const double lead = mean(env.mid, i) - 0.6 * low;
    if (lead > mostSnare) { mostSnare = lead; snare = i; }
    mostLow = (std::max)(mostLow, low);
  }
  const double half = std::fmod(snare + 0.5 * period, period);
  return mostSnare > 0.02 && mostLow > 0.02 && mean(env.low, snare) < 0.7 * mostLow &&
         mean(env.low, half) > 0.6 * mostLow;
}

}  // namespace

TempoAnalysis analyzeTempo(const float* mono, int64_t frames, int sampleRate) {
  TempoAnalysis out;
  if (mono == nullptr || sampleRate < 8000 || sampleRate > 192000) return out;
  if (frames < (int64_t)(sampleRate * 60.0 / kMaxBpm * 0.98)) return out;   // not even one beat
  const double rate = sampleRate;
  // Ten minutes is plenty to find a tempo in, and keeps a very long file from taking all day.
  const int64_t used = (std::min)(frames, (int64_t)sampleRate * 600);

  float peak = 0.0f;
  for (int64_t i = 0; i < used; i++) peak = (std::max)(peak, std::fabs(cleanSample(mono[i])));
  if (peak < 1e-4f) return out;

  Envelope env = onsetEnvelope(mono, used, sampleRate, peak);
  float strongest = 0.0f;
  for (float v : env.all) strongest = (std::max)(strongest, v);
  if (strongest < 0.02f) return out;

  const double duration = (double)frames / rate;
  const double envRate = rate / env.hop;

  // Where the first sound is, to tell a trimmed loop from a file with a gap in front.
  int64_t firstSound = 0;
  while (firstSound < used && std::fabs(cleanSample(mono[firstSound])) < 0.05f * peak) firstSound++;
  const bool startsAtOnce = firstSound < (int64_t)(0.03 * rate);

  // A very short file is read as the loop it almost always is: its envelope is repeated so there is a period to find.
  const bool isShort = duration < kShortSeconds;
  std::vector<float> wrapped;
  if (isShort) {
    const double loopFrames = (double)frames / env.hop;
    wrapped.assign((size_t)(12.0 * envRate), 0.0f);
    std::vector<float> one((size_t)std::llround(loopFrames), 0.0f);
    for (size_t t = 0; t < env.all.size(); t++) {
      // The end of the envelope folds onto the start, and the lead-in onto the end.
      long long j = (long long)t - env.lead;
      const long long len = (long long)one.size();
      j = ((j % len) + len) % len;
      one[(size_t)j] = (std::max)(one[(size_t)j], env.all[t]);
    }
    for (size_t t = 0; t < wrapped.size(); t++) {
      const double p = std::fmod((double)t, loopFrames);   // the fractional length, so the period is exact
      wrapped[t] = one[(std::min)(one.size() - 1, (size_t)p)];
    }
  }
  const std::vector<float>& x = isShort ? wrapped : env.all;

  const std::vector<float> r = autocorrelate(x);
  double bestBpm = 0.0, bestScore = 0.0;
  for (double bpm = kMinBpm; bpm <= kMaxBpm; bpm += 0.25) {
    const double s = combScore(r, envRate * 60.0 / bpm, bpm > 100.0) * tempoPrior(bpm);
    if (s > bestScore) { bestScore = s; bestBpm = bpm; }
  }
  if (bestBpm <= 0.0 || bestScore <= 0.0) return out;

  if (bestBpm < 100.0 && 2.0 * bestBpm <= kMaxBpm && snareBetweenBeats(env, envRate * 60.0 / bestBpm)) {
    bestBpm *= 2.0;
    bestScore = combScore(r, envRate * 60.0 / bestBpm, bestBpm > 100.0) * tempoPrior(bestBpm);
  }

  const Sparse sparse = sparsify(x);
  double period = refinePeriod(sparse, envRate * 60.0 / bestBpm, x.size());
  const double roughBpm = envRate * 60.0 / period;

  // Exact loop: the file is N beats long. Take such a tempo when it agrees with the onsets.
  int loopN = 0;
  {
    double pickScore = 0.0;
    const double refPulse = pulseStrength(sparse, period);
    for (int n = 1; n <= 64; n *= 2) {
      const double bpm = 60.0 * n / duration;
      if (bpm < kMinBpm - 0.01 || bpm > kMaxBpm + 0.01) continue;
      const double p = envRate * duration / n;
      const double off = std::fabs(bpm - roughBpm) / bpm;
      const double s = combScore(r, p, bpm > 100.0) * tempoPrior(bpm);
      // Close to what the onsets said (tighter when the file has a gap in front, where a match is more likely luck),
      // or, for a file that starts on its first hit, a different reading that the onsets support nearly as well.
      const bool close = off < (startsAtOnce ? 0.01 : 0.0015);
      // (An octave away is not a different reading to offer: that choice was made above.)
      const bool octave = std::fabs(bpm / roughBpm - 2.0) < 0.05 || std::fabs(bpm / roughBpm - 0.5) < 0.02;
      const bool rival = startsAtOnce && !octave && s > 0.8 * bestScore && pulseStrength(sparse, p) > 0.85 * refPulse;
      if (!close && !rival) continue;
      const double rank = s * (close ? 1.25 : 1.0);
      if (rank > pickScore) { pickScore = rank; loopN = n; }
    }
  }
  if (loopN > 0) period = envRate * duration / loopN;

  // Beats: track them on the real envelope, move each to its attack, and fit a line.
  const std::vector<int> tracked = trackBeats(env.all, period);
  std::vector<int64_t> beats;
  std::vector<float> weight, rises;
  for (int t : tracked) {
    // The flux fires as the attack enters the window, a little after the window's centre.
    const int64_t rough = (int64_t)(t - env.lead) * env.hop + env.window / 5;
    if (rough < -env.window || rough >= used) continue;
    float rise = 0.0f;
    const int64_t at = snapToAttack(mono, used, sampleRate, peak, (std::max)((int64_t)0, rough), &rise);
    beats.push_back((std::min)((std::max)(at, (int64_t)0), used - 1));
    weight.push_back(env.all[(size_t)t] / strongest * rise);
    rises.push_back(rise);
  }

  const double periodFrames = period * env.hop;
  const LineFit line = fitLine(beats, weight, periodFrames);
  // The tracker can hop between the beat and the off-beat in a syncopated part. A strong pulse in the onsets says the
  // tempo held anyway, so the beats that do sit on one line are enough.
  const bool steady = line.ok && line.rms < 0.025 && (line.kept > 0.6 || pulseStrength(sparse, period) > 0.25);

  double beatLength = periodFrames;   // frames per beat, in the file
  std::vector<int64_t> grid;
  if (loopN > 0) {
    beatLength = (double)frames / loopN;
    for (int i = 0; i < loopN; i++) grid.push_back((int64_t)std::llround(beatLength * i));
  } else if (steady && std::fabs(line.period - periodFrames) / periodFrames < 0.015) {
    beatLength = line.period;
    // Start at the first grid point where there is sound, not where the tracker happened to begin.
    // A syncopated part can pull the tracker onto the off-beats. Music mostly starts on a beat, so the grid through
    // the first hit wins unless the tracker's is clearly the stronger one.
    double anchor = line.start;
    float rise = 0.0f;
    const int64_t onset = snapToAttack(mono, used, sampleRate, peak, firstSound, &rise);
    double away = std::fabs((double)onset - anchor) / line.period;
    away = std::fabs(away - std::floor(away + 0.5));
    if (rise > 0.05f && away > 0.1 &&
        gridStrength(env, (double)onset, line.period, used) > 0.6 * gridStrength(env, anchor, line.period, used))
      anchor = (double)onset;
    double first = anchor - std::floor(anchor / line.period) * line.period;
    if (first > line.period - 0.03 * rate) first -= line.period;
    while (first < (double)firstSound - 0.08 * line.period) first += line.period;
    for (double f = first; f < (double)frames - 0.25 * line.period; f += line.period)
      grid.push_back((std::max)((int64_t)0, (int64_t)std::llround(f)));
  } else {
    for (int64_t b : beats)
      if (b >= firstSound - (int64_t)(0.08 * periodFrames) && (grid.empty() || b > grid.back())) grid.push_back(b);
  }
  if (grid.empty()) return out;

  out.bpm = 60.0 * rate / beatLength;
  out.halfBpm = out.bpm * 0.5;
  out.doubleBpm = out.bpm * 2.0;
  out.exactLoop = loopN > 0;
  out.beatFrames = grid;
  out.firstBeatFrame = grid.front();

  // Downbeat: of the four places bar one could start, the one with the most low-end hits. A trimmed loop starts on it.
  size_t down = 0;
  if (loopN == 0 && grid.size() > 4) {
    double best = -1.0;
    for (size_t phase = 0; phase < 4; phase++) {
      double sum = 0.0;
      int count = 0;
      for (size_t i = phase; i < grid.size(); i += 4) {
        const long long t = grid[i] / env.hop + env.lead;
        float low = 0.0f, mid = 0.0f;
        for (long long k = t - 6; k <= t + 4; k++) {
          if (k < 0 || k >= (long long)env.all.size()) continue;
          low = (std::max)(low, env.low[(size_t)k]);
          mid = (std::max)(mid, env.mid[(size_t)k]);
        }
        sum += (std::max)(0.0, (double)low - 0.3 * mid);
        count++;
      }
      double v = count > 0 ? sum / count : 0.0;
      if (phase == 0) v = v * 1.5 + 1e-6;   // the first beat, unless clearly beaten
      if (v > best) { best = v; down = phase; }
    }
  }
  out.firstDownbeatFrame = grid[down];

  if (loopN > 0) {
    out.loopBeats = loopN;
  } else {
    const int room = (int)std::floor((double)(frames - out.firstDownbeatFrame) / beatLength + 0.1);
    int n = 1;
    while (n * 2 <= (std::min)(room, 64)) n *= 2;
    out.loopBeats = room > 0 ? n : 0;
  }

  // Confidence: how periodic the onsets are, and how many beats have an onset on a straight line.
  const double periodic = (std::min)(1.0, (double)peakNear(r, period, 2.0) / 0.5);
  const double pulse = (std::min)(1.0, pulseStrength(sparse, period) / 0.4);
  double onBeat = 0.0;
  for (float v : rises) onBeat += v > 0.05f ? 1.0 : 0.0;
  onBeat = rises.empty() ? 0.0 : onBeat / (double)rises.size();
  const double straight = line.ok ? line.kept * (std::max)(0.0, 1.0 - line.rms / 0.04) : 0.0;
  double conf = 0.35 * periodic + 0.25 * pulse + 0.2 * onBeat + 0.2 * straight;
  conf *= (std::min)(1.0, 0.3 + 0.7 * pulse + 0.3 * periodic);
  if (loopN > 0 && startsAtOnce) conf = conf + 0.3 * (1.0 - conf);
  else if (duration < 3.0) conf *= 0.5;
  out.confidence = (float)(std::min)(1.0, (std::max)(0.0, conf));
  return out;
}

}  // namespace session
}  // namespace tp
