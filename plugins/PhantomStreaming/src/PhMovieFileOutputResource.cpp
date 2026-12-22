#include "PhMovieFileOutputResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhObjectMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhMovieFileOutputTarget.hpp"
#include "PhMovieFileReport.hpp"

#include <algorithm>

PhMovieFileOutputResource::PhMovieFileOutputResource()
    : _report(std::make_shared<PhMovieFileReport>(
          [this](const char *property) { notifyPropertyChanged(property); })) {}

PhMovieFileOutputResource::~PhMovieFileOutputResource() { _report->detach(); }

std::unique_ptr<PhOutputTarget>
PhMovieFileOutputResource::createTarget(const PhOutputBinding &binding) {
  (void)binding; // a file is named, not placed on a screen
  PhMovieFileOutputTarget::Settings settings;
  settings.assetName = name();
  settings.directory = _saveDirectory;
  settings.fileName = _fileName;
  settings.encoder.width = _resolution.x();
  settings.encoder.height = _resolution.y();
  settings.encoder.bitrate = _bitrateKbps * 1000;
  settings.encoder.audioBitrate = 192000;
  // What a player seeks to and an editor cuts at. The rest is as PhMovieFile
  // needs it: no B-frames, so that the first picture is at the movie's start.
  settings.encoder.keyframeInterval = 1.0;
  return std::make_unique<PhMovieFileOutputTarget>(std::move(settings),
                                                   _report);
}

void PhMovieFileOutputResource::setSaveDirectory(const std::string &directory) {
  if (_saveDirectory == directory)
    return;
  _saveDirectory = directory;
  invalidateTarget();
}

void PhMovieFileOutputResource::setFileName(const std::string &pattern) {
  if (_fileName == pattern)
    return;
  _fileName = pattern;
  invalidateTarget();
}

void PhMovieFileOutputResource::setResolution(const PhVector2i &resolution) {
  if (_resolution == resolution)
    return;
  _resolution = resolution;
  invalidateTarget();
}

void PhMovieFileOutputResource::setBitrate(int kbps) {
  kbps = std::clamp(kbps, 100, 400000);
  if (_bitrateKbps == kbps)
    return;
  _bitrateKbps = kbps;
  invalidateTarget();
}

std::string PhMovieFileOutputResource::lastFile() const {
  return _report->lastFile();
}

PhDiagnostic PhMovieFileOutputResource::status() const {
  return _report->status();
}

PH_REGISTRATION {
  PhType<PhMovieFileOutputResource>("MovieFileOutputResource")
      .module("Streaming")
      .constructor<>()
      .base<PhOutputResource>()
      .typeMeta(PhMeta::Label, "Movie File Output")
      .typeMeta(PhMeta::AssetIcon, "player-record")
      .typeMeta(PhMeta::AssetColor, "#e5a50a")
      .property("saveDirectory", &PhMovieFileOutputResource::saveDirectory,
                &PhMovieFileOutputResource::setSaveDirectory)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "directory")
      .meta(PhMeta::Description,
            "Where recordings go (project:// works). Empty is the project's "
            "recordings folder.")
      .property("fileName", &PhMovieFileOutputResource::fileName,
                &PhMovieFileOutputResource::setFileName)
      .meta(PhMeta::Description,
            "What a recording is called: {name} is this asset's name, {date} "
            "and {time} when it started. A name already taken gets a number; "
            "nothing is overwritten.")
      .property("resolution", &PhMovieFileOutputResource::resolution,
                &PhMovieFileOutputResource::setResolution)
      .meta(PhMeta::Description,
            "The movie's size; the canvas is fitted into it. Changed while "
            "recording, as any setting here, it goes on in a new file.")
      .property("bitrate", &PhMovieFileOutputResource::bitrate,
                &PhMovieFileOutputResource::setBitrate)
      .meta(PhMeta::Description, "Of the picture, in kilobits per second.")
      .readOnlyProperty("lastFile", &PhMovieFileOutputResource::lastFile)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "The recording last written.")
      .readOnlyProperty("status", &PhMovieFileOutputResource::status)
      .meta(PhMeta::Transient);
}
