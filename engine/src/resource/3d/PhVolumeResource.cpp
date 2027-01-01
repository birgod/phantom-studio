#include "resource/3d/PhVolumeResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhLog.hpp"
#include "core/PhSideBySide.hpp"
#include "core/PhString.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhFileSequence.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <optional>
#include <system_error>
#include <utility>

namespace {

using Film = PhVolumeResource::Film;

// What `other` has besides.
void add(PhVolumeContents &all, const PhVolumeContents &other) {
  if (all.writtenBy.empty())
    all.writtenBy = other.writtenBy;
  for (const auto &channel : other.channels) {
    const auto it = std::ranges::find(all.channels, channel);
    if (it == all.channels.end()) {
      all.channels.push_back(channel);
      continue;
    }
    if (channel.box.isValid()) {
      it->box.expand(channel.box.min);
      it->box.expand(channel.box.max);
    }
    if (channel.cellSize > 0.0f)
      it->cellSize = it->cellSize > 0.0f
                         ? std::min(it->cellSize, channel.cellSize)
                         : channel.cellSize;
  }
}

} // namespace

PhVolumeResource::PhVolumeResource()
    : _film(std::make_shared<const Film>()),
      _problem(std::make_shared<const std::string>()) {}
PhVolumeResource::~PhVolumeResource() = default;

void PhVolumeResource::setSourcePath(const std::string &path) {
  if (_sourcePath == path)
    return;
  _sourcePath = path;
  notifyPropertyChanged("sourcePath");
}

void PhVolumeResource::setSequence(bool isSequence) {
  if (_isSequence == isSequence)
    return;
  _isSequence = isSequence;
  notifyPropertyChanged("sequence");
}

void PhVolumeResource::setFrameRate(double rate) {
  rate = std::clamp(rate, 0.01, 1000.0);
  if (_frameRate == rate)
    return;
  _frameRate = rate;
  notifyPropertyChanged("frameRate");
}

void PhVolumeResource::setUpAxis(PhVolumeUpAxis axis) {
  if (_upAxis == axis)
    return;
  _upAxis = axis;
  notifyPropertyChanged("upAxis");
}

bool PhVolumeResource::isZUp() const {
  if (_upAxis != PhVolumeUpAxis::Auto)
    return _upAxis == PhVolumeUpAxis::Z;
  return PhString::toLower(film()->contents.writtenBy).find("blender") !=
         std::string::npos;
}

double PhVolumeResource::duration() const {
  return static_cast<double>(film()->files.size()) / _frameRate;
}

bool PhVolumeResource::isShape() const {
  using Kind = PhVolumeContents::Channel::Kind;
  const auto &channels = film()->contents.channels;
  const auto has = [&](Kind kind) {
    return std::ranges::find(channels, kind,
                             &PhVolumeContents::Channel::kind) !=
           channels.end();
  };
  return has(Kind::Shape) && !has(Kind::Number);
}

std::string PhVolumeResource::channels() const {
  using Kind = PhVolumeContents::Channel::Kind;
  std::string said;
  for (const auto &channel : film()->contents.channels)
    said += std::format("{}{}{}", said.empty() ? "" : ", ", channel.name,
                        channel.kind == Kind::Color   ? " (colour)"
                        : channel.kind == Kind::Shape ? " (shape)"
                                                      : "");
  return said;
}

std::string PhVolumeResource::problem() const { return *_problem.get(); }

bool PhVolumeResource::claimsFile(const std::string &path) {
  const auto found = PhFileSequence::of(path);
  if (!found.isOne())
    return true;
  std::error_code error;
  return std::filesystem::equivalent(PhFilePath::fromUtf8(found.files.front()),
                                     PhFilePath::resolve(path), error);
}

bool PhVolumeResource::loadSource(const std::string &path) {
  setSourcePath(path);
  onLoad();
  return !film()->files.empty();
}

// The others keep their names: it is one frame that was renamed.
void PhVolumeResource::sourceMoved(const std::string &newPath) {
  setSourcePath(newPath);
}

void PhVolumeResource::onLoad() {
  _readPath = _sourcePath;
  _readSequence = _isSequence;
  auto film = std::make_shared<Film>();
  std::string problem;
  if (!_sourcePath.empty()) {
    const std::string path = PhFilePath::resolveString(_sourcePath);
    const auto *codec = PhVolumeCodecFor(path);
    auto files = PhFileSequence::of(path).files;
    if (!_isSequence && !files.empty())
      files = {path};
    if (files.empty())
      problem = "There is no such file.";
    else if (!codec)
      problem = "Nothing reads such a file: a .vdb needs the OpenVDB plugin.";
    std::vector<PhVolumeContents> each(problem.empty() ? files.size() : 0);
    std::vector<std::string> errors(each.size());
    phSideBySide(each.size(), [&](size_t i) {
      if (!codec->describe(files[i], each[i], errors[i]) && errors[i].empty())
        errors[i] = "It could not be read.";
    });
    size_t broken = 0;
    for (size_t i = 0; i < each.size(); ++i) {
      if (errors[i].empty()) {
        add(film->contents, each[i]);
        film->files.push_back(files[i]);
      } else {
        if (broken++ == 0)
          problem = std::format(
              "{}: {}",
              PhFilePath::toUtf8(PhFilePath::fromUtf8(files[i]).filename()),
              errors[i]);
        // It counts as a frame, which its time goes by.
        film->files.push_back(files[i]);
      }
    }
    if (broken == each.size())
      film->files.clear();
    else if (broken > 1)
      problem += std::format(" (and {} more)", broken - 1);
  }
  if (!problem.empty())
    PH_LOG_ERROR("{}: {}", _sourcePath, problem);
  _film.set(std::move(film));
  _problem.set(std::make_shared<const std::string>(std::move(problem)));
  markDirty();
  notifyPropertyChanged("frameCount");
}

void PhVolumeResource::onEdited() {
  if (_sourcePath != _readPath || _isSequence != _readSequence)
    onLoad();
}

void PhVolumeResource::onUnload() { _film.set(std::make_shared<const Film>()); }

PH_REGISTRATION {
  PhEnum<PhVolumeUpAxis>("VolumeUpAxis")
      .module("Resource")
      .value("Auto", PhVolumeUpAxis::Auto)
      .value("Y", PhVolumeUpAxis::Y)
      .value("Z", PhVolumeUpAxis::Z);

  using R = PhVolumeResource;
  PhType<R>("VolumeResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Effects")
      .constructor<>()
      .base<PhResource>()
      // Said here as well, for one that no plugin reads to say so itself.
      .typeMeta(PhMeta::Extensions, "vdb")
      .typeMeta(PhMeta::CodecExtensions, "VolumeCodecInterface")
      .typeMeta(PhMeta::ClaimsFile, "claimsFile")
      .typeMeta(PhMeta::OnlyClaimed)
      .typeMeta(PhMeta::ShownBy, "VolumeRendererComponent3d volume")
      .typeMeta(PhMeta::AssetIcon, "box")
      .typeMeta(PhMeta::AssetColor, "#c98a6b")
      .typeMeta(PhMeta::Description,
                "Smoke, a fire, a cloud or a shape made in another program: a "
                ".vdb, or numbered ones, a frame each.")
      .staticMethod("claimsFile", &R::claimsFile)
      .meta(PhMeta::Internal)
      .meta(PhMeta::Description,
            "Whether the file at a path is a volume, or the first of several "
            "that are one.")
      .property("sourcePath", &R::sourcePath, &R::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Volumes (*.vdb)")
      .meta(PhMeta::Description,
            "The file, or any of some that are numbered, like "
            "smoke.0001.vdb.")
      .property("sequence", &R::isSequence, &R::setSequence)
      .meta(PhMeta::Description,
            "Plays the files numbered like it, a frame each. Off, it is this "
            "one file.")
      .property("frameRate", &R::frameRate, &R::setFrameRate)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Description,
            "How many of the files go by in a second. They do not say it "
            "themselves.")
      .property("upAxis", &R::upAxis, &R::setUpAxis)
      .meta(PhMeta::Description,
            "Which way is up in the file: Y as Houdini has it, Z as Blender "
            "has. Auto takes Z where the file says it is Blender's.")
      .readOnlyProperty("channels", &R::channels)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "What is in it, by the names in the file.")
      .readOnlyProperty("frameCount", &R::frameCount)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How many files it plays.")
      .readOnlyProperty("duration", &R::duration)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How long that takes.")
      .readOnlyProperty("problem", &R::problem)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Why the file did not read, when it did not.");
}
