#include "PhSoundFontResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhSnapshot.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include "PhSoundFont.hpp"

#include <format>
#include <mutex>

struct PhSoundFontResource::Impl {
  mutable std::mutex mutex; // it is read on another thread
  std::string sourcePath;
  std::string why; // there is no font
  PhSnapshot<PhSoundFont> font;
};

PhSoundFontResource::PhSoundFontResource() : _impl(std::make_unique<Impl>()) {}
PhSoundFontResource::~PhSoundFontResource() = default;

std::string PhSoundFontResource::sourcePath() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->sourcePath;
}
void PhSoundFontResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->sourcePath == shortened)
      return;
    _impl->sourcePath = shortened;
  }
  edited();
}

bool PhSoundFontResource::loadSource(const std::string &path) {
  setSourcePath(path);
  return true;
}

size_t PhSoundFontResource::contentBytes() const {
  const auto held = font();
  return held ? held->bytes() : 0;
}
bool PhSoundFontResource::canReleaseContent() const {
  return !sourcePath().empty();
}

std::shared_ptr<const PhSoundFont> PhSoundFontResource::font() const {
  return _impl->font.get();
}

void PhSoundFontResource::onLoad() {
  const std::string path = sourcePath();
  std::string why;
  std::shared_ptr<const PhSoundFont> font;
  if (!path.empty()) {
    PhFile file(path);
    if (file.open(PhFile::ReadOnly))
      font = PhSoundFont::read(file.readAllBytes(), &why);
    else
      why = "the file cannot be opened";
  }
  _impl->font.set(std::move(font));
  std::lock_guard lock(_impl->mutex);
  _impl->why = std::move(why);
}

void PhSoundFontResource::onUnload() { _impl->font.set(nullptr); }
// What plays keeps the sounds it has until there are others.
void PhSoundFontResource::onReload() { onLoad(); }
void PhSoundFontResource::onEdited() { onLoad(); }

int PhSoundFontResource::soundCount() const {
  const auto held = font();
  return held ? static_cast<int>(held->presets().size()) : 0;
}
std::string PhSoundFontResource::sounds() const {
  std::string text;
  if (const auto held = font())
    for (const PhSoundFontPreset &preset : held->presets())
      text += std::format("{}{}:{} {}", text.empty() ? "" : "\n", preset.bank,
                          preset.program, preset.name);
  return text;
}

PhDiagnostic PhSoundFontResource::status() const {
  std::lock_guard lock(_impl->mutex);
  if (!_impl->why.empty())
    return PhDiagnostic::error(
        std::format("The SoundFont cannot be read: {}.", _impl->why));
  return PhDiagnostic::ok("");
}

PH_REGISTRATION {
  PhType<PhSoundFontResource>("SoundFontResource")
      .module("SoundFont")
      .typeMeta(PhMeta::Category, "Media")
      .typeMeta(PhMeta::Label, "SoundFont")
      .typeMeta(PhMeta::Description,
                "Recorded instruments (.sf2), for a SoundFont Player.")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Extensions, "sf2")
      .property("sourcePath", &PhSoundFontResource::sourcePath,
                &PhSoundFontResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "SoundFont (*.sf2)")
      .meta(PhMeta::Description, "The file.")
      .readOnlyProperty("soundCount", &PhSoundFontResource::soundCount)
      .meta(PhMeta::Description, "How many sounds it has.")
      .readOnlyProperty("sounds", &PhSoundFontResource::sounds)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Its sounds, one a line: bank, program and name. Bank 128 has the "
            "drum kits.")
      .readOnlyProperty("status", &PhSoundFontResource::status);
}
