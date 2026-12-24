#include "resource/vector/PhSvgResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "codec/vector/PhSvg.hpp"
#include "core/PhLog.hpp"
#include "core/PhSnapshot.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <format>
#include <utility>
#include <vector>

namespace {

// "a, b and c"
std::string listed(const std::vector<std::string> &all) {
  std::string list;
  for (size_t i = 0; i < all.size(); ++i)
    list += (i == 0 ? "" : i + 1 == all.size() ? " and " : ", ") + all[i];
  return list;
}

} // namespace

struct PhSvgResource::Impl {
  PhSnapshot<Drawing> drawing;
  std::string sourcePath;
  // The file last read: an edit reads again only when the path moved off it.
  std::string readPath;
  PhStatus status;
};

PhSvgResource::PhSvgResource() : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}
PhSvgResource::~PhSvgResource() = default;

std::shared_ptr<const PhSvgResource::Drawing> PhSvgResource::drawing() const {
  return _impl->drawing.get();
}

void PhSvgResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->sourcePath == shortened)
    return;
  _impl->sourcePath = shortened;
  notifyPropertyChanged("sourcePath");
}

const std::string &PhSvgResource::sourcePath() const {
  return _impl->sourcePath;
}

bool PhSvgResource::loadSource(const std::string &path) {
  setSourcePath(path);
  // A loaded one is told by reading the new file (in the background).
  if (isLoaded())
    edited();
  return true;
}

void PhSvgResource::sourceMoved(const std::string &newPath) {
  // What was read is of the same file.
  const bool current = _impl->readPath == _impl->sourcePath;
  setSourcePath(newPath);
  if (current)
    _impl->readPath = _impl->sourcePath;
}

PhVector2f PhSvgResource::size() const {
  const auto drawing = _impl->drawing.get();
  return drawing ? drawing->picture.size : PhVector2f{0.0f, 0.0f};
}

int PhSvgResource::shapeCount() const {
  const auto drawing = _impl->drawing.get();
  return drawing ? static_cast<int>(drawing->picture.shapes.size()) : 0;
}

PhDiagnostic PhSvgResource::status() const { return _impl->status.get(); }

void PhSvgResource::onLoad() {
  _impl->readPath = _impl->sourcePath;
  PhSvg::Result read;
  if (_impl->sourcePath.empty()) {
    read.error = "Choose a file.";
  } else if (PhFile file(_impl->sourcePath); !file.open(PhFile::ReadOnly)) {
    read.error = "The file is not there, or cannot be opened.";
  } else {
    read = PhSvg::read(file.readAll());
  }
  std::shared_ptr<Drawing> drawing;
  if (read.document) {
    drawing = std::make_shared<Drawing>();
    drawing->document = read.document;
    drawing->picture = read.document->picture();
    drawing->surface = drawing->picture.surface();
    drawing->notInPicture = listed(read.notInPicture);
  }
  _impl->drawing.set(drawing);
  if (!drawing) {
    if (!_impl->sourcePath.empty())
      PH_LOG_ERROR("{}: {}", _impl->sourcePath, read.error);
    _impl->status.error(read.error);
  } else if (!read.leftOut.empty()) {
    const bool text = (std::ranges::count(read.leftOut, "text") > 0);
    _impl->status.warning(std::format(
        "Not shown of the file: {}.{}", listed(read.leftOut),
        text ? " Text is once its letters are made into outlines in the "
               "program it was drawn in."
             : ""));
  } else {
    const std::string &onlyInLayers = drawing->notInPicture;
    _impl->status.ok(std::format(
        "{} shapes.{}", drawing->picture.shapes.size(),
        onlyInLayers.empty()
            ? ""
            : std::format(" Only a layer shows its {}.", onlyInLayers)));
  }
  markDirty();
  notifyPropertyChanged("size");
  notifyPropertyChanged("shapeCount");
}

void PhSvgResource::onReload() { onLoad(); }

void PhSvgResource::onEdited() {
  if (_impl->sourcePath != _impl->readPath)
    onLoad();
}

void PhSvgResource::onUnload() {
  _impl->drawing.set(nullptr);
  _impl->status.notInUse();
}

bool PhSvgResource::loadsInBackground() const {
  return !_impl->sourcePath.empty();
}

size_t PhSvgResource::contentBytes() const {
  const auto drawing = _impl->drawing.get();
  if (!drawing)
    return 0;
  const PhVectorPicture::Surface &surface = drawing->surface;
  size_t bytes =
      surface.points.size() * sizeof(PhVector2f) +
      (surface.indices.size() + surface.shapes.size()) * sizeof(uint32_t);
  for (const PhVectorPicture::Shape &shape : drawing->picture.shapes)
    for (const PhOutlines::Outline &outline : shape.outlines)
      bytes += outline.size() * sizeof(PhVector2f);
  return bytes;
}

bool PhSvgResource::canReleaseContent() const {
  return !_impl->sourcePath.empty() && _impl->readPath == _impl->sourcePath;
}

PH_REGISTRATION {
  PhType<PhSvgResource>("SvgResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Texture")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Extensions, "svg")
      .typeMeta(PhMeta::PacksSource, true)
      .typeMeta(PhMeta::AssetKind, "svg")
      .typeMeta(PhMeta::AssetIcon, "vector-triangle")
      .typeMeta(PhMeta::ShownBy, "SvgComponent3d picture")
      .typeMeta(PhMeta::Description,
                "A drawing of outlines from an SVG file, sharp at any size: "
                "shown in a layer, or given a thickness in a 3D scene.")
      .property("sourcePath", &PhSvgResource::sourcePath,
                &PhSvgResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "SVG (*.svg)")
      .readOnlyProperty("size", &PhSvgResource::size)
      .meta(PhMeta::Description, "In pixels, as the file gives it.")
      .readOnlyProperty("shapeCount", &PhSvgResource::shapeCount)
      .meta(PhMeta::Description, "How many shapes it is made of.")
      .readOnlyProperty("status", &PhSvgResource::status)
      .meta(PhMeta::Description,
            "What of the file is not shown, or why it could not be read.");
}
