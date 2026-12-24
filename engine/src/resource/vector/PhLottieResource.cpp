#include "resource/vector/PhLottieResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhSnapshot.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <format>
#include <map>
#include <utility>

namespace {
// Pictures are often written into them.
constexpr int64_t kLargestFile = 256 << 20;

PhVariant parametersOf(const std::vector<PhLottie::Slot> &slots) {
  using Kind = PhLottie::Slot::Kind;
  using Members = std::map<std::string, PhVariant>;
  auto list = std::make_shared<std::vector<PhVariant>>();
  for (const PhLottie::Slot &slot : slots) {
    auto item = std::make_shared<Members>();
    (*item)["name"] = slot.name;
    (*item)["type"] = std::string(slot.kind == Kind::Color   ? "color"
                                  : slot.kind == Kind::Point ? "float2"
                                  : slot.kind == Kind::Text  ? "text"
                                                             : "float");
    (*item)["description"] = std::string(
        slot.kind == Kind::Color
            ? "Left open in the file. How opaque it is, the file says."
            : "Left open in the file.");
    (*item)["default"] = slot.value;
    if (slot.kind == Kind::Percent) {
      (*item)["min"] = 0.0;
      (*item)["max"] = 100.0;
    }
    list->push_back(PhVariant(std::move(item)));
  }
  return PhVariant(std::move(list));
}
} // namespace

PhLottieResource::File::File(std::string json, std::string folder)
    : _json(std::move(json)), _folder(std::move(folder)),
      _parameters(parametersOf({})) {
  auto read = std::make_shared<PhLottie>();
  if (!read->load(_json, _folder))
    return;
  _size = {read->width(), read->height()};
  _duration = read->duration();
  _frameRate = read->frameRate();
  _missing = read->missingPictures();
  _markers = read->markers();
  _parameters = parametersOf(read->openValues());
  _first = std::move(read);
}

PhLottieResource::File::~File() = default;

std::shared_ptr<PhLottie> PhLottieResource::File::open() const {
  if (!isValid())
    return nullptr;
  {
    std::lock_guard lock(_mutex);
    if (_first)
      return std::exchange(_first, nullptr);
  }
  auto another = std::make_shared<PhLottie>();
  return another->load(_json, _folder) ? another : nullptr;
}

struct PhLottieResource::Impl {
  PhSnapshot<File> file;
  std::string sourcePath;
  // The file last read: an edit reads again only when the path moved off it.
  std::string readPath;
  PhStatus status;
};

PhLottieResource::PhLottieResource() : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}
PhLottieResource::~PhLottieResource() = default;

std::shared_ptr<const PhLottieResource::File> PhLottieResource::file() const {
  return _impl->file.get();
}

bool PhLottieResource::claimsFile(const std::string &path) {
  PhFile file(path);
  return file.open(PhFile::ReadOnly) && file.size() <= kLargestFile &&
         PhLottie::isOne(file.readAll());
}

void PhLottieResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->sourcePath == shortened)
    return;
  _impl->sourcePath = shortened;
  notifyPropertyChanged("sourcePath");
}

const std::string &PhLottieResource::sourcePath() const {
  return _impl->sourcePath;
}

bool PhLottieResource::loadSource(const std::string &path) {
  setSourcePath(path);
  // A loaded one is told by reading the new file (in the background).
  if (isLoaded())
    edited();
  return true;
}

void PhLottieResource::sourceMoved(const std::string &newPath) {
  // What was read is of the same file.
  const bool current = _impl->readPath == _impl->sourcePath;
  setSourcePath(newPath);
  if (current)
    _impl->readPath = _impl->sourcePath;
}

PhVector2f PhLottieResource::size() const {
  const auto file = _impl->file.get();
  return file ? file->size() : PhVector2f{0.0f, 0.0f};
}

double PhLottieResource::duration() const {
  const auto file = _impl->file.get();
  return file ? file->duration() : 0.0;
}

float PhLottieResource::frameRate() const {
  const auto file = _impl->file.get();
  return file ? file->frameRate() : 0.0f;
}

std::vector<std::string> PhLottieResource::markers() const {
  std::vector<std::string> names;
  if (const auto file = _impl->file.get())
    for (const PhLottie::Marker &marker : file->markers())
      names.push_back(marker.name);
  return names;
}

PhDiagnostic PhLottieResource::status() const { return _impl->status.get(); }

void PhLottieResource::onLoad() {
  _impl->readPath = _impl->sourcePath;
  const std::string &path = _impl->sourcePath;
  std::shared_ptr<const File> read;
  std::string error;
  if (path.empty()) {
    error = "Choose a file.";
  } else if (PhFile file(path); !file.open(PhFile::ReadOnly)) {
    error = "The file is not there, or cannot be opened.";
  } else if (file.size() > kLargestFile) {
    error = "The file is too large.";
  } else {
    const auto slash = path.find_last_of("/\\");
    read = std::make_shared<const File>(
        file.readAll(),
        slash == std::string::npos ? "." : path.substr(0, slash));
    if (!read->isValid()) {
      error = "The file is no Lottie animation.";
      read.reset();
    }
  }
  _impl->file.set(read);
  if (!read) {
    if (!path.empty())
      PH_LOG_ERROR("{}: {}", path, error);
    _impl->status.error(error);
  } else if (const auto &missing = read->missing(); !missing.empty()) {
    _impl->status.warning(std::format(
        "{}{} not there: the file's pictures have to lie beside it as they did "
        "where it was made. Import the whole folder.",
        missing.front(),
        missing.size() == 1
            ? " is"
            : std::format(" and {} more are", missing.size() - 1)));
  } else {
    _impl->status.ok(std::format("{:g} x {:g}, {:.1f} seconds.",
                                 read->size().x(), read->size().y(),
                                 read->duration()));
  }
  markDirty();
  incrementVersion();
  for (const char *property : {"size", "duration", "frameRate", "markers"})
    notifyPropertyChanged(property);
}

void PhLottieResource::onReload() { onLoad(); }

void PhLottieResource::onEdited() {
  if (_impl->sourcePath != _impl->readPath)
    onLoad();
}

void PhLottieResource::onUnload() {
  _impl->file.set(nullptr);
  _impl->status.notInUse();
}

bool PhLottieResource::loadsInBackground() const {
  return !_impl->sourcePath.empty();
}

size_t PhLottieResource::contentBytes() const {
  const auto file = _impl->file.get();
  return file ? file->bytes() : 0;
}

bool PhLottieResource::canReleaseContent() const {
  return !_impl->sourcePath.empty() && _impl->readPath == _impl->sourcePath;
}

PH_REGISTRATION {
  PhType<PhLottieResource>("LottieResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Media")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Extensions, "json")
      .typeMeta(PhMeta::PacksSource, true)
      .typeMeta(PhMeta::ClaimsFile, "claimsFile")
      .typeMeta(PhMeta::OnlyClaimed)
      .typeMeta(PhMeta::AssetKind, "lottie")
      .typeMeta(PhMeta::AssetIcon, "keyframes")
      .typeMeta(PhMeta::AssetColor, "#00c1a2")
      .typeMeta(PhMeta::Description,
                "An animation of shapes from a Lottie file, as After Effects "
                "(Bodymovin), Figma and others export them: sharp at any size.")
      .staticMethod("claimsFile", &PhLottieResource::claimsFile)
      .meta(PhMeta::Internal)
      .meta(PhMeta::Description, "Whether the file at a path is one.")
      .property("sourcePath", &PhLottieResource::sourcePath,
                &PhLottieResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Lottie (*.json)")
      .readOnlyProperty("size", &PhLottieResource::size)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "In pixels, as the file gives it.")
      .readOnlyProperty("duration", &PhLottieResource::duration)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Unit, "s")
      .readOnlyProperty("frameRate", &PhLottieResource::frameRate)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "What it was made at. It is shown at the scene's own rate, with "
            "the moments between two frames worked out.")
      .readOnlyProperty("markers", &PhLottieResource::markers)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The parts of it that have names: a Lottie's Marker is one of "
            "them.")
      .readOnlyProperty("status", &PhLottieResource::status)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Which of its pictures are not there, or why it could not be "
            "read.");
}
