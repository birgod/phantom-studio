#include "resource/vector/PhLottieResource.hpp"

#include "animation/PhLottieContents.hpp"
#include "asset/PhAssetMeta.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhSnapshot.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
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
    (*item)["type"] = std::string(slot.kind == Kind::Color      ? "color"
                                  : slot.kind == Kind::Point    ? "float2"
                                  : slot.kind == Kind::Text     ? "text"
                                  : slot.kind == Kind::Gradient ? "gradient"
                                  : slot.kind == Kind::Picture  ? "picture"
                                                                : "float");
    (*item)["description"] = std::string(
        slot.kind == Kind::Color
            ? "Left open in the file. How opaque it is, the file says."
        : slot.kind == Kind::Picture
            ? "Left open in the file. A texture in place of the file's own."
            : "Left open in the file.");
    (*item)["default"] = slot.value;
    if (slot.kind == Kind::Picture)
      (*item)["empty"] = std::string("The file's own");
    if (slot.kind == Kind::Percent) {
      (*item)["min"] = 0.0;
      (*item)["max"] = 100.0;
    }
    list->push_back(PhVariant(std::move(item)));
  }
  return PhVariant(std::move(list));
}
} // namespace

PhLottieResource::File::File(PhLottieFile &file, size_t animation)
    : _folder(file.folder), _packed(file.packed) {
  PhLottieFile::Animation &from = file.animations[animation];
  _name = std::move(from.name);
  _json = std::move(from.json);
  _themes = std::move(from.themes);
  _theme = file.theme(from.theme);
  auto read = std::make_shared<PhLottie>();
  const bool isOne = read->load(_json, _folder, _packed);
  _contents = read->contents();
  if (!isOne)
    return;
  _size = {read->width(), read->height()};
  _duration = read->duration();
  _frameRate = read->frameRate();
  _missing = read->missingPictures();
  _markers = read->markers();
  _first = std::move(read);
}

std::shared_ptr<const PhLottieFile::Theme>
PhLottieResource::File::theme(const std::string &name) const {
  if (name == kNoTheme)
    return nullptr;
  if (!name.empty())
    for (const auto &each : _themes)
      if (each->id == name)
        return each;
  return _theme;
}

PhArchive PhLottieResource::File::themed(const std::string &name) const {
  const auto one = theme(name);
  return one ? _contents->themed(one->rules, _name) : PhArchive();
}

PhVariant PhLottieResource::File::parameters(const std::string &theme) const {
  return parametersOf(_contents->openValues(themed(theme)));
}

std::vector<std::string> PhLottieResource::File::openPictures() const {
  std::vector<std::string> names;
  for (const PhLottie::Slot &slot : _contents->openValues())
    if (slot.kind == PhLottie::Slot::Kind::Picture)
      names.push_back(slot.name);
  return names;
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
  return another->load(_json, _folder, _packed) ? another : nullptr;
}

struct PhLottieResource::Impl {
  struct Files {
    std::vector<std::shared_ptr<const File>> all; // never none, nor invalid
    size_t first = 0;
    size_t bytes = 0;
    Machines machines;
    std::shared_ptr<const PhLottieMachine> machine;
  };
  PhSnapshot<Files> files;
  std::string sourcePath;
  // The file last read: an edit reads again only when the path moved off it.
  std::string readPath;
  PhStatus status;
};

PhLottieResource::PhLottieResource() : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}
PhLottieResource::~PhLottieResource() = default;

std::shared_ptr<const PhLottieResource::File>
PhLottieResource::file(const std::string &name) const {
  const auto files = _impl->files.get();
  if (!files)
    return nullptr;
  if (!name.empty())
    for (const auto &each : files->all)
      if (each->name() == name)
        return each;
  return files->all[files->first];
}

std::vector<std::string> PhLottieResource::themes() const {
  std::vector<std::string> ids;
  if (const auto first = file())
    for (const auto &theme : first->themes())
      ids.push_back(theme->id);
  return ids;
}

PhLottieResource::Machines PhLottieResource::machines() const {
  const auto files = _impl->files.get();
  return files ? files->machines : Machines();
}

std::shared_ptr<const PhLottieMachine>
PhLottieResource::machine(const std::string &name) const {
  const auto files = _impl->files.get();
  if (!files || name == kNone)
    return nullptr;
  if (!name.empty())
    for (const auto &each : files->machines)
      if (each->id == name)
        return each;
  return files->machine;
}

std::vector<std::string> PhLottieResource::stateMachines() const {
  std::vector<std::string> ids;
  for (const auto &each : machines())
    ids.push_back(each->id);
  return ids;
}

std::vector<std::string> PhLottieResource::animations() const {
  std::vector<std::string> names;
  if (const auto files = _impl->files.get(); files && files->all.size() > 1)
    for (const auto &each : files->all)
      names.push_back(each->name());
  return names;
}

bool PhLottieResource::claimsFile(const std::string &path) {
  PhFile file(path);
  return file.open(PhFile::ReadOnly) && file.size() <= kLargestFile &&
         PhLottieFile::isOne(file.readAll());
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
  const auto first = file();
  return first ? first->size() : PhVector2f{0.0f, 0.0f};
}

double PhLottieResource::duration() const {
  const auto first = file();
  return first ? first->duration() : 0.0;
}

float PhLottieResource::frameRate() const {
  const auto first = file();
  return first ? first->frameRate() : 0.0f;
}

std::vector<std::string> PhLottieResource::markers() const {
  std::vector<std::string> names;
  if (const auto first = file())
    for (const PhLottie::Marker &marker : first->markers())
      names.push_back(marker.name);
  return names;
}

PhDiagnostic PhLottieResource::status() const { return _impl->status.get(); }

void PhLottieResource::onLoad() {
  _impl->readPath = _impl->sourcePath;
  const std::string &path = _impl->sourcePath;
  auto read = std::make_shared<Impl::Files>();
  // What of it is not shown as it should be.
  std::string error, less;
  if (path.empty()) {
    error = "Choose a file.";
  } else if (PhFile file(path); !file.open(PhFile::ReadOnly)) {
    error = "The file is not there, or cannot be opened.";
  } else if (file.size() > kLargestFile) {
    error = "The file is too large.";
  } else {
    PhLottieFile found = PhLottieFile::read(file.readAll(), path);
    for (size_t i = 0; i < found.animations.size(); ++i) {
      const std::string theme = found.animations[i].theme;
      auto each = std::make_shared<const File>(found, i);
      if (!each->isValid()) {
        less = std::format("{} in it is no animation.", each->name());
        continue;
      }
      if (i == found.first)
        read->first = read->all.size();
      if (less.empty() && !theme.empty() && !found.theme(theme))
        less = std::format("The theme {} is not in the file.", theme);
      read->bytes += each->bytes();
      read->all.push_back(std::move(each));
    }
    for (const auto &theme : found.themes)
      if (less.empty())
        less = theme->leftOut;
    if (less.empty())
      less = found.leftOut;
    for (const auto &machine : found.machines)
      if (less.empty())
        less = machine->leftOut;
    read->machines = std::move(found.machines);
    read->machine = std::move(found.machine);
    if (found.packed)
      for (const auto &[name, bytes] : *found.packed)
        read->bytes += bytes.size();
    if (read->all.empty())
      error = "The file is no Lottie animation.";
  }
  if (!error.empty()) {
    _impl->files.set(nullptr);
    if (!path.empty())
      PH_LOG_ERROR("{}: {}", path, error);
    _impl->status.error(error);
  } else {
    _impl->files.set(read);
    std::vector<std::string> missing;
    bool isArchive = false;
    for (const auto &each : read->all) {
      isArchive |= !each->name().empty();
      missing.insert(missing.end(), each->missing().begin(),
                     each->missing().end());
    }
    // Those within the file are called by their kind (missingPictures()).
    const auto inside =
        std::ranges::stable_partition(missing, [](const std::string &name) {
          return !name.starts_with("data:");
        });
    const std::string kind =
        inside.empty() ? std::string() : inside.front().substr(5);
    missing.erase(inside.begin(), inside.end());
    const PhVector2f pixels = size();
    if (missing.empty() && !kind.empty())
      _impl->status.warning(std::format(
          "A picture in it cannot be read: {}. Have it written as PNG, JPEG or "
          "WebP.",
          kind));
    else if (!missing.empty())
      _impl->status.warning(std::format(
          "{}{} not there: {}", missing.front(),
          missing.size() == 1
              ? " is"
              : std::format(" and {} more are", missing.size() - 1),
          isArchive ? "the file came without."
                    : "the file's pictures have to lie beside it as they did "
                      "where it was made. Import the whole folder."));
    else if (!less.empty())
      _impl->status.warning(less);
    else
      _impl->status.ok(std::format(
          "{:g} x {:g}, {:.1f} seconds{}.", pixels.x(), pixels.y(), duration(),
          read->all.size() > 1
              ? std::format(", the first of {} animations", read->all.size())
              : ""));
  }
  markDirty();
  incrementVersion();
  for (const char *property : {"size", "duration", "frameRate", "markers",
                               "animations", "themes", "stateMachines"})
    notifyPropertyChanged(property);
}

void PhLottieResource::onReload() { onLoad(); }

void PhLottieResource::onEdited() {
  if (_impl->sourcePath != _impl->readPath)
    onLoad();
}

void PhLottieResource::onUnload() {
  _impl->files.set(nullptr);
  _impl->status.notInUse();
}

bool PhLottieResource::loadsInBackground() const {
  return !_impl->sourcePath.empty();
}

size_t PhLottieResource::contentBytes() const {
  const auto files = _impl->files.get();
  return files ? files->bytes : 0;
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
      .typeMeta(PhMeta::Extensions, "json lottie")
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
      .meta(PhMeta::PathFilter, "Lottie (*.json *.lottie)")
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
      .readOnlyProperty("animations", &PhLottieResource::animations)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The names of the animations in a file (.lottie) that has more "
            "than one: a Lottie's Clip is one of them. Size, Duration and the "
            "others are of the one it shows first.")
      .readOnlyProperty("themes", &PhLottieResource::themes)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The ids of the themes in a file (.lottie) that has some: a "
            "Lottie's Theme is one of them.")
      .readOnlyProperty("stateMachines", &PhLottieResource::stateMachines)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The ids of the state machines in a file (.lottie) that does "
            "something when it is pointed at: a Lottie's State Machine is one "
            "of them.")
      .readOnlyProperty("status", &PhLottieResource::status)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Which of its pictures are not there, or why it could not be "
            "read.");
}
