// The renderer's real work for a cache miss: read the project, say what will be missing, render it (cache.h).
#include <algorithm>

#include "cache.h"
#include "songfile.h"
#include "stemrender.h"
#include "tracks.h"

namespace tp {
namespace {

bool buildSong(const std::string& bytes, const RenderOptions& options, const std::string& outWav,
               const std::function<void(double)>& progress, const std::atomic<bool>* cancel, SongInfo* info,
               std::string* error) {
  SongFile file;
  if (!readSong(bytes, &file, error)) return false;
  FitOptions fit;
  fit.gmFont = (options.gmFont && options.gmFontBytes > 0) || options.gmFontRead;
  const FitReport report = checkSong(file, fit);
  if (!report.canRender) {
    *error = report.issues.empty() ? "This song cannot be rendered." : report.issues.front().text;
    return false;
  }
  if (cancel->load()) return false;
  const RenderResult r = renderSong(file, options, outWav, progress, cancel);
  if (!r.ok) {
    *error = r.error;
    return false;
  }
  info->sampleRate = r.sampleRate;
  info->musicalFrames = r.musicalFrames;
  info->fileFrames = r.fileFrames;
  info->bpm = r.bpm;
  info->beats = r.beats;
  info->tempoChanges = r.tempoChanges;
  info->cut = r.cut;
  info->peak = r.peak;
  info->title = file.name;
  info->warnings = r.warnings;
  info->issues = report.issues;
  SongStems stems;
  info->stemsRead = readSongStems(file, &stems);
  info->stemGroups = std::move(stems.groups);
  return true;
}

bool buildStems(const std::string& bytes, const RenderOptions& options, const std::vector<session::StemGroup>& groups,
                const std::string& plainWav, const std::string& prefix, const std::function<void(double)>& progress,
                const std::atomic<bool>* cancel, std::vector<session::StemLayer>* layers, std::string* error) {
  SongFile file;
  if (!readSong(bytes, &file, error)) return false;
  StemResult r = renderStems(file, options, groups, plainWav, prefix, progress, cancel);
  if (!r.ok) {
    *error = r.error;
    return false;
  }
  *layers = std::move(r.layers);
  return true;
}

}  // namespace

SongRenderer::SongRenderer(std::string folder) : SongRenderer(std::move(folder), buildSong, buildStems) {}

}  // namespace tp
