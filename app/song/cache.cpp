// See cache.h. No engine here. A render is published as: drop the old .json, rename the new .wav into place, then
// write the .json through a rename. A .json therefore only ever sits beside the whole file it describes.
#include "cache.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <new>
#include <system_error>

#include "json.h"
#include "session.h"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread/qos.h>
#elif defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#ifndef TP_ENGINE_PIN
#define TP_ENGINE_PIN "unknown"
#endif

namespace tp {
namespace {

namespace fs = std::filesystem;

constexpr int kFormat = 1;
constexpr size_t kKeyLength = 32;
constexpr uintmax_t kMaxJsonBytes = 1 << 20;
constexpr int kWavHeader = 44;
constexpr double kMaxFrames = 1e12;

// ---- The hash: MurmurHash3, 128 bit, x64 variant (public domain), reading bytes in a fixed order --------------------

uint64_t rotl(uint64_t v, int by) { return (v << by) | (v >> (64 - by)); }

uint64_t fmix(uint64_t k) {
  k ^= k >> 33;
  k *= 0xff51afd7ed558ccdULL;
  k ^= k >> 33;
  k *= 0xc4ceb9fe1a85ec53ULL;
  k ^= k >> 33;
  return k;
}

uint64_t word(const unsigned char* p, size_t n) {   // up to 8 bytes, little-endian on every machine
  uint64_t v = 0;
  for (size_t i = 0; i < n; i++) v |= static_cast<uint64_t>(p[i]) << (8 * i);
  return v;
}

struct Digest {
  uint64_t a = 0, b = 0;
};

constexpr uint64_t kC1 = 0x87c37b91114253d5ULL, kC2 = 0x4cf5ad432745937fULL;

Digest hash128(std::string_view data) {
  const auto* p = reinterpret_cast<const unsigned char*>(data.data());
  const size_t n = data.size();
  uint64_t h1 = 0, h2 = 0;
  const auto first = [](uint64_t k) { return rotl(k * kC1, 31) * kC2; };
  const auto second = [](uint64_t k) { return rotl(k * kC2, 33) * kC1; };
  size_t at = 0;
  for (; at + 16 <= n; at += 16) {
    h1 ^= first(word(p + at, 8));
    h1 = (rotl(h1, 27) + h2) * 5 + 0x52dce729;
    h2 ^= second(word(p + at + 8, 8));
    h2 = (rotl(h2, 31) + h1) * 5 + 0x38495ab5;
  }
  const size_t rest = n - at;
  if (rest > 8) h2 ^= second(word(p + at + 8, rest - 8));
  if (rest > 0) h1 ^= first(word(p + at, std::min<size_t>(rest, 8)));
  h1 ^= n;
  h2 ^= n;
  h1 += h2;
  h2 += h1;
  h1 = fmix(h1);
  h2 = fmix(h2);
  h1 += h2;
  h2 += h1;
  return {h1, h2};
}

std::string hex(const Digest& d) {
  static const char kDigits[] = "0123456789abcdef";
  std::string out(kKeyLength, '0');
  for (int i = 0; i < 16; i++) {
    out[static_cast<size_t>(i)] = kDigits[(d.a >> (60 - 4 * i)) & 15];
    out[static_cast<size_t>(16 + i)] = kDigits[(d.b >> (60 - 4 * i)) & 15];
  }
  return out;
}

void put(std::string* out, uint64_t v) {
  for (int i = 0; i < 8; i++) out->push_back(static_cast<char>((v >> (8 * i)) & 0xff));
}

// ---- One entry on disk ----------------------------------------------------------------------------------------------

fs::path entry(const std::string& folder, const std::string& key, const char* suffix) {
  return fs::path(folder) / (key + suffix);
}

bool readWhole(const fs::path& path, uintmax_t limit, std::string* out) {
  std::error_code failed;
  if (!fs::is_regular_file(path, failed)) return false;
  const uintmax_t size = fs::file_size(path, failed);
  if (failed || size > limit) return false;
  std::ifstream file(path, std::ios::binary);
  out->resize(static_cast<size_t>(size));
  if (size > 0) file.read(&(*out)[0], static_cast<std::streamsize>(size));
  return file && static_cast<uintmax_t>(file.gcount()) == size;
}

bool number(const json::Value& root, const char* name, double low, double high, double* out) {
  const json::Value* v = root.find(name);
  if (!v || !v->isNumber() || !(v->number >= low && v->number <= high)) return false;
  *out = v->number;
  return true;
}

bool readInfo(const json::Value& root, SongInfo* out) {
  double rate = 0, musical = 0, frames = 0;
  if (!number(root, "sampleRate", 8000, 192000, &rate) || !number(root, "fileFrames", 1, kMaxFrames, &frames) ||
      !number(root, "musicalFrames", 1, frames, &musical) || !number(root, "bpm", 0, 1e6, &out->bpm) ||
      !number(root, "beats", 0, kMaxFrames, &out->beats) || !number(root, "peak", 0, 1e39, &out->peak))
    return false;
  out->sampleRate = static_cast<int>(rate);
  out->musicalFrames = static_cast<int64_t>(musical);
  out->fileFrames = static_cast<int64_t>(frames);
  const json::Value *tempo = root.find("tempoChanges"), *cut = root.find("cut"), *title = root.find("title");
  const json::Value *warnings = root.find("warnings"), *issues = root.find("issues");
  if (!tempo || !cut || !title || !warnings || !warnings->isArray() || !issues || !issues->isArray()) return false;
  out->tempoChanges = tempo->flag(false);
  out->cut = cut->flag(false);
  out->title = title->text("");
  for (const json::Value& w : warnings->array) out->warnings.push_back(w.text(""));
  for (const json::Value& i : issues->array) {
    const json::Value *code = i.find("code"), *text = i.find("text");
    if (!code || !text) return false;
    out->issues.push_back({code->text(""), text->text("")});
  }
  if (const json::Value* stems = root.find("stemGroups"); stems && stems->isArray()) {
    out->stemsRead = true;
    for (const json::Value& v : stems->array) {
      double id = 0;
      const json::Value* name = v.find("name");
      if (!number(v, "id", 1, session::kMaxStemGroups, &id) || !name) return false;
      session::StemGroup g;
      g.id = static_cast<int>(id);
      g.kind = session::StemGroup::Kind::Effect;
      g.name = name->text("");
      out->stemGroups.push_back(std::move(g));
    }
    if (!session::validStemGroups(out->stemGroups) || out->stemGroups.size() > size_t(session::kMaxStemGroups)) return false;
  }
  return true;
}

std::string writeInfo(const std::string& key, const SongInfo& info) {
  json::Value root = json::Value::objectOf();
  const auto finite = [](double v) { return std::isfinite(v) ? v : 0.0; };
  root.set("format", json::Value::of(kFormat));
  root.set("key", json::Value::of(key));
  root.set("sampleRate", json::Value::of(info.sampleRate));
  root.set("musicalFrames", json::Value::of(static_cast<double>(info.musicalFrames)));
  root.set("fileFrames", json::Value::of(static_cast<double>(info.fileFrames)));
  root.set("bpm", json::Value::of(finite(info.bpm)));
  root.set("beats", json::Value::of(finite(info.beats)));
  root.set("tempoChanges", json::Value::of(info.tempoChanges));
  root.set("cut", json::Value::of(info.cut));
  root.set("peak", json::Value::of(finite(info.peak)));
  root.set("title", json::Value::of(info.title));
  json::Value warnings = json::Value::arrayOf(), issues = json::Value::arrayOf();
  for (const std::string& w : info.warnings) warnings.array.push_back(json::Value::of(w));
  for (const FitIssue& i : info.issues) {
    json::Value one = json::Value::objectOf();
    one.set("code", json::Value::of(i.code));
    one.set("text", json::Value::of(i.text));
    issues.array.push_back(std::move(one));
  }
  root.set("warnings", std::move(warnings));
  root.set("issues", std::move(issues));
  if (info.stemsRead) {
    json::Value stems = json::Value::arrayOf();
    for (const session::StemGroup& g : info.stemGroups) {
      json::Value one = json::Value::objectOf();
      one.set("id", json::Value::of(g.id));
      one.set("name", json::Value::of(g.name));
      stems.array.push_back(std::move(one));
    }
    root.set("stemGroups", std::move(stems));
  }
  return json::write(root);
}

// The header app/song/wavfile.cpp writes, and a file exactly as long as it and the .json say.
bool wavAgrees(const fs::path& path, const SongInfo& info) {
  std::error_code failed;
  const uintmax_t size = fs::file_size(path, failed);
  const uint64_t data = static_cast<uint64_t>(info.fileFrames) * 8;
  if (failed || size != kWavHeader + data) return false;
  unsigned char h[kWavHeader];
  std::ifstream file(path, std::ios::binary);
  if (!file.read(reinterpret_cast<char*>(h), kWavHeader)) return false;
  return std::memcmp(h, "RIFF", 4) == 0 && std::memcmp(h + 8, "WAVEfmt ", 8) == 0 && word(h + 4, 4) == 36 + data &&
         word(h + 20, 2) == 3 && word(h + 22, 2) == 2 && word(h + 24, 4) == static_cast<uint64_t>(info.sampleRate) &&
         word(h + 34, 2) == 32 && std::memcmp(h + 36, "data", 4) == 0 && word(h + 40, 4) == data;
}

bool publish(const std::string& folder, const std::string& key, const fs::path& made, const SongInfo& info) {
  std::error_code failed;
  fs::remove(entry(folder, key, ".json"), failed);
  if (failed) return false;
  fs::rename(made, entry(folder, key, ".wav"), failed);
  if (failed) return false;
  std::string error;
  return session::writeFileWhole(entry(folder, key, ".json").string(), writeInfo(key, info), &error);
}

// ---- One stem set on disk -------------------------------------------------------------------------------------------

std::string layerSuffix(int id) { return id ? ".s" + std::to_string(id) + ".wav" : std::string(".rest.wav"); }

// A stem file as stems.cpp writes it: 16-bit stereo, and exactly as long as it says.
bool stemAgrees(const fs::path& path, uint64_t frames) {
  std::error_code failed;
  const uintmax_t size = fs::file_size(path, failed);
  if (failed || size != kWavHeader + frames * 4) return false;
  unsigned char h[kWavHeader];
  std::ifstream file(path, std::ios::binary);
  if (!file.read(reinterpret_cast<char*>(h), kWavHeader)) return false;
  return std::memcmp(h, "RIFF", 4) == 0 && std::memcmp(h + 8, "WAVEfmt ", 8) == 0 && word(h + 20, 2) == 1 &&
         word(h + 22, 2) == 2 && word(h + 34, 2) == 16 && word(h + 40, 4) == frames * 4;
}

bool publishStems(const std::string& folder, const std::string& key, uint64_t frames,
                  const std::vector<session::StemLayer>& layers) {
  std::error_code failed;
  fs::remove(entry(folder, key, ".stems.json"), failed);
  if (failed) return false;
  json::Value root = json::Value::objectOf(), list = json::Value::arrayOf();
  for (const session::StemLayer& l : layers) {
    const std::string suffix = layerSuffix(l.id);
    fs::rename(entry(folder, key, (".new" + suffix).c_str()), entry(folder, key, suffix.c_str()), failed);
    if (failed) return false;
    json::Value one = json::Value::objectOf();
    one.set("id", json::Value::of(l.id));
    one.set("scale", json::Value::of(std::isfinite(l.scale) ? l.scale : 0.0));
    one.set("silent", json::Value::of(l.silent));
    list.array.push_back(std::move(one));
  }
  root.set("format", json::Value::of(kFormat));
  root.set("key", json::Value::of(key));
  root.set("frames", json::Value::of(static_cast<double>(frames)));
  root.set("layers", std::move(list));
  std::string error;
  return session::writeFileWhole(entry(folder, key, ".stems.json").string(), json::write(root), &error);
}

// ---- Pruning --------------------------------------------------------------------------------------------------------

bool isLayer(const std::string& suffix) {
  for (int id = 0; id <= session::kMaxStemGroups; id++)
    if (suffix == layerSuffix(id)) return true;
  return false;
}

// The key of a file this cache could have made, else empty. Compared character by character, so another program's
// file with letters the platform cannot convert is simply not ours.
std::string ourKey(const fs::path& path, std::string* suffix) {
  std::string name;
  const fs::path file = path.filename();   // held: native() is a reference into it
  for (const auto c : file.native()) {
    if (c < 32 || c > 126) return "";
    name.push_back(static_cast<char>(c));
  }
  if (name.size() <= kKeyLength || name.find_first_not_of("0123456789abcdef") != kKeyLength) return "";
  *suffix = name.substr(kKeyLength);
  for (const char* ours : {".wav", ".json", ".json.saving", ".wav.part", ".new.wav", ".new.wav.part", ".rest.wav",
                           ".stems.json", ".stems.json.saving", ".new.rest.wav", ".new.rest.wav.part",
                           ".new.pass0.wav", ".new.pass0.wav.part", ".new.pass1.wav", ".new.pass1.wav.part"})
    if (*suffix == ours) return name.substr(0, kKeyLength);
  for (int id = 1; id <= session::kMaxStemGroups; id++)
    for (const char* around : {"", ".new"})
      for (const char* tail : {"", ".part"})
        if (*suffix == around + layerSuffix(id) + tail && (!*tail || *around)) return name.substr(0, kKeyLength);
  return "";
}

struct Stored {
  uint64_t bytes = 0;
  fs::file_time_type used{};
  bool wav = false, json = false;
  std::vector<fs::path> leftovers;
};

std::map<std::string, Stored> listEntries(const std::string& folder) {
  std::map<std::string, Stored> found;
  std::error_code failed;
  for (fs::directory_iterator it(folder, failed), end; !failed && it != end; it.increment(failed)) {
    std::error_code bad;
    std::string suffix;
    const std::string key = ourKey(it->path(), &suffix);
    if (key.empty() || !fs::is_regular_file(it->symlink_status(bad))) continue;
    Stored& s = found[key];
    const bool sidecar = suffix == ".json" || suffix == ".stems.json";   // a stem set counts as whole with its REST
    if (suffix != ".wav" && !sidecar && !isLayer(suffix)) {
      s.leftovers.push_back(it->path());
      continue;
    }
    const uintmax_t size = fs::file_size(it->path(), bad);
    if (!bad) s.bytes += size;
    if (sidecar) s.used = fs::last_write_time(it->path(), bad), s.json = true;
    else if (suffix == ".wav" || suffix == ".rest.wav") s.wav = true;
  }
  return found;
}

void removeEntry(const std::string& folder, const std::string& key) {
  std::error_code ignored;
  fs::remove(entry(folder, key, ".json"), ignored);   // first: without it there is no hit
  fs::remove(entry(folder, key, ".stems.json"), ignored);
  fs::remove(entry(folder, key, ".wav"), ignored);
  for (int id = 0; id <= session::kMaxStemGroups; id++) fs::remove(entry(folder, key, layerSuffix(id).c_str()), ignored);
}

void pruneFolder(const std::string& folder, uint64_t maxBytes, const std::set<std::string>& keep) {
  std::vector<std::pair<fs::file_time_type, std::string>> oldest;
  std::map<std::string, Stored> found = listEntries(folder);
  uint64_t total = 0;
  for (auto& [key, s] : found) {
    const bool kept = keep.count(key) > 0;
    std::error_code ignored;
    if (!kept)
      for (const fs::path& p : s.leftovers) fs::remove(p, ignored);
    if (!kept && !(s.wav && s.json)) {
      removeEntry(folder, key);
      continue;
    }
    total += s.bytes;
    if (!kept) oldest.emplace_back(s.used, key);
  }
  std::sort(oldest.begin(), oldest.end());
  for (size_t i = 0; i < oldest.size() && total > maxBytes; i++) {
    removeEntry(folder, oldest[i].second);
    total -= found[oldest[i].second].bytes;
  }
}

// Rendering must not make the screen or the sound stutter.
void lowerPriority() {
#if defined(_WIN32)
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__APPLE__)
  pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#elif defined(__linux__)   // Android too: there a nice value belongs to one thread
  setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
#endif
}

// Whether some voice in the file is a SoundFont voice: `"engine":"sf"`. A look at the bytes, so that this library needs
// no engine; a voice the song never plays counts too, which only costs that song one new render.
bool hasSoundFontVoice(std::string_view file) {
  constexpr std::string_view kName = "\"engine\"", kValue = "\"sf\"";
  const auto skipSpace = [file](size_t at) {
    while (at < file.size() && (file[at] == ' ' || file[at] == '\t' || file[at] == '\r' || file[at] == '\n')) at++;
    return at;
  };
  for (size_t at = file.find(kName); at != std::string_view::npos; at = file.find(kName, at + 1)) {
    size_t next = skipSpace(at + kName.size());
    if (next >= file.size() || file[next] != ':') continue;
    next = skipSpace(next + 1);
    if (file.compare(next, kValue.size(), kValue) == 0) return true;
  }
  return false;
}

}  // namespace

FontReader fontFileReader(const std::string& path) {
  std::error_code ignored;
  if (path.empty() || !fs::is_regular_file(fs::path(path), ignored)) return nullptr;
  return [path] {
    std::string bytes;
    if (!readWhole(fs::path(path), size_t(64) << 20, &bytes)) bytes.clear();
    return std::vector<uint8_t>(bytes.begin(), bytes.end());
  };
}

std::string songKey(std::string_view fileBytes, const RenderOptions& options) {
  const Digest file = hash128(fileBytes);
  const double limit = std::min(options.maxSeconds, 1200.0);   // the render's own ceiling
  uint64_t limitBits = 0;
  std::memcpy(&limitBits, &limit, sizeof limitBits);
  std::string all = "tp-song";
  all += '\0';
  all += TP_ENGINE_PIN;
  all += '\0';
  put(&all, static_cast<uint64_t>(kRendererVersion));
  put(&all, static_cast<uint64_t>(options.sampleRate));
  put(&all, options.seed);
  put(&all, limitBits);
  put(&all, options.foldTail ? 1 : 0);
  const bool font = (options.gmFont && options.gmFontBytes > 0) || options.gmFontRead;
  put(&all, font && hasSoundFontVoice(fileBytes) ? 1 : 0);
  put(&all, fileBytes.size());
  put(&all, file.a);
  put(&all, file.b);
  return hex(hash128(all));
}

bool findSong(const std::string& folder, const std::string& key, CachedSong* out) {
  std::string text;
  json::Value root;
  if (!readWhole(entry(folder, key, ".json"), kMaxJsonBytes, &text) || !json::parse(text, &root)) return false;
  const json::Value *format = root.find("format"), *named = root.find("key");
  if (!format || format->num(0) != kFormat || !named || named->text("") != key) return false;
  CachedSong song;
  const fs::path wav = entry(folder, key, ".wav");
  if (!readInfo(root, &song.info) || !wavAgrees(wav, song.info)) return false;
  std::error_code ignored;
  fs::last_write_time(entry(folder, key, ".json"), fs::file_time_type::clock::now(), ignored);
  song.wavPath = wav.string();
  *out = std::move(song);
  return true;
}

std::string stemsKey(const std::string& songKey, const std::vector<session::StemGroup>& groups) {
  std::string all = "tp-stems";
  all += '\0';
  all += songKey;
  std::vector<const session::StemGroup*> order;
  for (const session::StemGroup& g : groups) order.push_back(&g);
  std::sort(order.begin(), order.end(), [](const auto* a, const auto* b) { return a->id < b->id; });
  for (const session::StemGroup* g : order) {
    put(&all, static_cast<uint64_t>(g->id));
    put(&all, static_cast<uint64_t>(g->kind));
    put(&all, g->kind == session::StemGroup::Kind::Tracks ? g->tracks : 0);
  }
  return hex(hash128(all));
}

bool findStems(const std::string& folder, const std::string& key, std::vector<session::StemLayer>* out) {
  std::string text;
  json::Value root;
  if (!readWhole(entry(folder, key, ".stems.json"), kMaxJsonBytes, &text) || !json::parse(text, &root)) return false;
  const json::Value *format = root.find("format"), *named = root.find("key"), *list = root.find("layers");
  double frames = 0;
  if (!format || format->num(0) != kFormat || !named || named->text("") != key || !list || !list->isArray() ||
      list->array.empty() || list->array.size() > static_cast<size_t>(session::kStemIds) ||
      !number(root, "frames", 1, kMaxFrames, &frames))
    return false;
  std::vector<session::StemLayer> layers;
  for (const json::Value& v : list->array) {
    session::StemLayer l;
    double id = 0;
    const json::Value* silent = v.find("silent");
    if (!number(v, "id", 0, session::kMaxStemGroups, &id) || !number(v, "scale", 0, 1e6, &l.scale) || !silent)
      return false;
    l.id = static_cast<int>(id);
    l.silent = silent->flag(false);
    const fs::path path = entry(folder, key, layerSuffix(l.id).c_str());
    if (!stemAgrees(path, static_cast<uint64_t>(frames))) return false;
    l.file = path.string();
    layers.push_back(std::move(l));
  }
  std::error_code ignored;
  fs::last_write_time(entry(folder, key, ".stems.json"), fs::file_time_type::clock::now(), ignored);
  *out = std::move(layers);
  return true;
}

// ---- The worker -----------------------------------------------------------------------------------------------------

SongRenderer::SongRenderer(std::string folder, SongBuild build, StemBuild stems)
    : folder_(std::move(folder)), build_(std::move(build)), stemBuild_(std::move(stems)) {
  thread_ = std::thread([this] { work(); });
}

SongRenderer::~SongRenderer() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stop_ = true;
    if (running_) running_->cancel.store(true);
  }
  wake_.notify_all();
  thread_.join();
}

SongRenderer::Id SongRenderer::requestFile(std::string path, const RenderOptions& options) {
  auto job = std::make_shared<Job>();
  job->path = std::move(path);
  job->fromFile = true;
  job->options = options;
  return enqueue(std::move(job));
}

SongRenderer::Id SongRenderer::requestBytes(std::string fileBytes, const RenderOptions& options) {
  auto job = std::make_shared<Job>();
  job->bytes = std::move(fileBytes);
  job->options = options;
  return enqueue(std::move(job));
}

SongRenderer::Id SongRenderer::requestStemsFile(std::string path, const RenderOptions& options,
                                                std::vector<session::StemGroup> groups) {
  auto job = std::make_shared<Job>();
  job->path = std::move(path);
  job->fromFile = true;
  job->options = options;
  job->groups = std::move(groups);
  return enqueue(std::move(job));
}

SongRenderer::Id SongRenderer::requestStemsBytes(std::string fileBytes, const RenderOptions& options,
                                                 std::vector<session::StemGroup> groups) {
  auto job = std::make_shared<Job>();
  job->bytes = std::move(fileBytes);
  job->options = options;
  job->groups = std::move(groups);
  return enqueue(std::move(job));
}

SongRenderer::Id SongRenderer::enqueue(std::shared_ptr<Job> job) {
  Id id = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    id = job->id = ++lastId_;
    job->state.status = SongStatus::Waiting;
    jobs_[id] = job;
    queue_.push_back(std::move(job));
  }
  wake_.notify_one();
  return id;
}

SongState SongRenderer::state(Id id) const {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto found = jobs_.find(id);
  if (found == jobs_.end()) return SongState();
  SongState out = found->second->state;
  out.progress = out.status == SongStatus::Ready ? 1.0 : found->second->progress.load();
  return out;
}

void SongRenderer::cancelLocked(Job& job) {
  if (job.state.status != SongStatus::Waiting && job.state.status != SongStatus::Rendering) return;
  job.state.status = SongStatus::Cancelled;
  job.cancel.store(true);
  queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [&job](const auto& q) { return q.get() == &job; }),
               queue_.end());
}

void SongRenderer::cancel(Id id) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto found = jobs_.find(id);
  if (found != jobs_.end()) cancelLocked(*found->second);
}

void SongRenderer::forget(Id id) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto found = jobs_.find(id);
  if (found == jobs_.end()) return;
  cancelLocked(*found->second);
  jobs_.erase(found);
}

void SongRenderer::prune(uint64_t maxBytes, std::set<std::string> keep) {
  std::lock_guard<std::mutex> files(files_);
  keep.insert(busy_.begin(), busy_.end());
  {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [id, job] : jobs_)
      if (job->state.status == SongStatus::Ready) {
        keep.insert(job->state.key);
        keep.insert(job->state.stemKey);
      }
  }
  pruneFolder(folder_, maxBytes, keep);
}

void SongRenderer::work() {
  lowerPriority();
  std::unique_lock<std::mutex> lock(mutex_);
  for (;;) {
    wake_.wait(lock, [this] { return stop_ || !queue_.empty(); });
    if (stop_) return;
    running_ = queue_.front();
    queue_.pop_front();
    running_->state.status = SongStatus::Rendering;
    const std::shared_ptr<Job> job = running_;
    lock.unlock();
    try {
      handle(*job);
    } catch (const std::bad_alloc&) {
      fail(*job, "There is not enough memory to render this song.");
    } catch (...) {
      fail(*job, "The song could not be rendered.");
    }
    hold("");
    std::string().swap(job->bytes);
    lock.lock();
    running_.reset();
    if (queue_.empty()) failures_.clear();
  }
}

void SongRenderer::handle(Job& job) {
  if (job.fromFile && !readWhole(fs::path(job.path), kMaxSongFileBytes, &job.bytes))
    return fail(job, "The song file could not be read. It may be missing or too large.");
  if (job.cancel.load()) return;
  const std::string key = songKey(job.bytes, job.options);
  const bool stems = !job.groups.empty();
  const std::string stemKey = stems ? stemsKey(key, job.groups) : std::string();
  std::string earlier;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    job.state.key = key;
    job.state.stemKey = stemKey;
    for (const std::string& k : {key, stemKey}) {
      const auto failed = failures_.find(k);
      if (failed != failures_.end() && job.id <= failed->second.upTo) earlier = failed->second.message;
    }
  }
  if (!earlier.empty()) return fail(job, earlier);
  hold(key);
  if (stems) {
    if (!stemBuild_) return fail(job, "Stems cannot be made here.");
    if (!session::validStemGroups(job.groups)) return fail(job, "Those stem groups cannot be used.");
    hold(stemKey);
  }
  CachedSong song;
  double done = 0;
  if (!findSong(folder_, key, &song)) {
    done = stems ? 1.0 / static_cast<double>(job.groups.size() + 1) : 1.0;
    if (!make(job, key, done, &song)) return;
  }
  if (!stems) return ready(job, song);
  makeStems(job, song, stemKey, done);
}

// The new render is made under another name, so whatever is already at `key` is untouched until it is complete.
// `share` is its part of the request's progress. False when it failed (said) or was cancelled.
bool SongRenderer::make(Job& job, const std::string& key, double share, CachedSong* song) {
  std::error_code ignored;
  fs::create_directories(folder_, ignored);
  const fs::path made = entry(folder_, key, ".new.wav");
  SongInfo info;
  std::string error;
  const auto progress = [&job, share](double v) { job.progress.store(share * v); };
  bool ok = build_(job.bytes, job.options, made.string(), progress, &job.cancel, &info, &error);
  if (ok && !job.cancel.load()) {
    std::lock_guard<std::mutex> files(files_);
    ok = publish(folder_, key, made, info) && findSong(folder_, key, song);
    if (!ok) error = "The clip could not be written. Is the disk full, or the folder read-only?";
  }
  fs::remove(made, ignored);   // already renamed away when all went well
  if (job.cancel.load()) return false;
  if (ok) return true;
  if (error.empty()) error = "The song could not be rendered.";
  remember(job, key, error);
  return false;
}

// The plain render is in: say so, then find or make the layers beside it.
void SongRenderer::makeStems(Job& job, const CachedSong& plain, const std::string& key, double done) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    job.state.song = plain;
    job.state.plainReady = true;
  }
  std::vector<session::StemLayer> layers;
  bool ok = findStems(folder_, key, &layers);
  std::string error;
  if (!ok) {
    std::error_code ignored;
    const auto progress = [&job, done](double v) { job.progress.store(done + (1 - done) * v); };
    const std::string prefix = entry(folder_, key, ".new").string();
    std::vector<session::StemLayer> made;
    ok = stemBuild_(job.bytes, job.options, job.groups, plain.wavPath, prefix, progress, &job.cancel, &made, &error);
    if (ok && !job.cancel.load()) {
      std::lock_guard<std::mutex> files(files_);
      ok = publishStems(folder_, key, static_cast<uint64_t>(plain.info.fileFrames), made) &&
           findStems(folder_, key, &layers);
      if (!ok) {
        removeEntry(folder_, key);   // no half set
        error = "The stems could not be written. Is the disk full, or the folder read-only?";
      }
    }
    for (int id = 0; id <= session::kMaxStemGroups; id++)
      fs::remove(entry(folder_, key, (".new" + layerSuffix(id)).c_str()), ignored);
  }
  if (job.cancel.load()) return;
  if (!ok) return remember(job, key, error.empty() ? "The stems could not be rendered." : error);
  std::lock_guard<std::mutex> lock(mutex_);
  if (job.state.status != SongStatus::Rendering) return;   // cancelled meanwhile
  job.state.status = SongStatus::Ready;
  job.state.layers = std::move(layers);
}

void SongRenderer::remember(Job& job, const std::string& key, const std::string& error) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    failures_[key] = {lastId_, error};
  }
  fail(job, error);
}

void SongRenderer::ready(Job& job, const CachedSong& song) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (job.state.status != SongStatus::Rendering) return;   // cancelled meanwhile
  job.state.status = SongStatus::Ready;
  job.state.song = song;
  job.state.plainReady = true;
}

void SongRenderer::fail(Job& job, const std::string& message) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (job.state.status != SongStatus::Rendering) return;
  job.state.status = SongStatus::Failed;
  job.state.message = message;
}

void SongRenderer::hold(const std::string& key) {
  std::lock_guard<std::mutex> files(files_);
  if (key.empty()) busy_.clear();
  else busy_.insert(key);
}

}  // namespace tp
