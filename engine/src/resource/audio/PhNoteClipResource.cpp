#include "resource/audio/PhNoteClipResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "audio/PhNoteClip.hpp"
#include "core/PhLog.hpp"
#include "core/PhSnapshot.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <format>

struct PhNoteClipResource::Impl {
  std::string sourcePath;
  PhSnapshot<PhNoteClip> clip{std::make_shared<const PhNoteClip>()};
};

PhNoteClipResource::PhNoteClipResource() : _impl(std::make_unique<Impl>()) {}
PhNoteClipResource::~PhNoteClipResource() = default;

const std::string &PhNoteClipResource::sourcePath() const {
  return _impl->sourcePath;
}
void PhNoteClipResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->sourcePath == shortened)
    return;
  _impl->sourcePath = shortened;
  edited();
}

bool PhNoteClipResource::loadSource(const std::string &path) {
  setSourcePath(path);
  return true;
}

std::shared_ptr<const PhNoteClip> PhNoteClipResource::clip() const {
  return _impl->clip.get();
}

void PhNoteClipResource::setClip(std::shared_ptr<const PhNoteClip> clip) {
  _impl->clip.set(clip ? std::move(clip)
                       : std::make_shared<const PhNoteClip>());
  notifyPropertyChanged("length");
  if (loadStatus() == PhResourceStatus::Ready) {
    incrementVersion();
    changed().notify({PhResourceStatus::Ready, version()});
  }
}

void PhNoteClipResource::onLoad() {
  if (_impl->sourcePath.empty())
    return;
  PhFile file(_impl->sourcePath);
  if (!file.open(PhFile::ReadOnly)) {
    PH_LOG_WARN("MIDI File: cannot open {}", _impl->sourcePath);
    return;
  }
  std::string why;
  auto clip = phReadMidiFile(file.readAllBytes(), &why);
  if (!clip) {
    PH_LOG_WARN("MIDI File: {}: {}", _impl->sourcePath, why);
    return;
  }
  setClip(std::make_shared<const PhNoteClip>(std::move(*clip)));
}

void PhNoteClipResource::onUnload() {
  _impl->clip.set(std::make_shared<const PhNoteClip>());
}
// What plays keeps the notes it has until there are others.
void PhNoteClipResource::onReload() { onLoad(); }
void PhNoteClipResource::onEdited() { onLoad(); }

double PhNoteClipResource::length() const { return clip()->length; }
double PhNoteClipResource::tempo() const { return clip()->tempoAt(0.0); }
std::string PhNoteClipResource::timeSignature() const {
  const auto held = clip();
  return std::format("{}/{}", held->beatsPerBar, held->beatUnit);
}
int PhNoteClipResource::noteCount() const {
  return static_cast<int>(clip()->notes.size());
}
std::string PhNoteClipResource::tracks() const {
  std::string text;
  const auto held = clip();
  for (size_t i = 0; i < held->trackNames.size(); ++i)
    text +=
        std::format("{}{} {}", i > 0 ? "\n" : "", i + 1, held->trackNames[i]);
  return text;
}

PH_REGISTRATION {
  PhType<PhNoteClipResource>("NoteClipResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Media")
      .typeMeta(PhMeta::Label, "MIDI File")
      .typeMeta(PhMeta::Description,
                "The notes of a MIDI file, for a Note Clip Player.")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Extensions, "mid midi")
      .property("sourcePath", &PhNoteClipResource::sourcePath,
                &PhNoteClipResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "MIDI (*.mid *.midi)")
      .meta(PhMeta::Description, "The file.")
      .readOnlyProperty("length", &PhNoteClipResource::length)
      .meta(PhMeta::Description, "How long it is, in quarter notes.")
      .readOnlyProperty("tempo", &PhNoteClipResource::tempo)
      .meta(PhMeta::Description, "The tempo it begins with.")
      .readOnlyProperty("timeSignature", &PhNoteClipResource::timeSignature)
      .meta(PhMeta::Description, "What a bar is.")
      .readOnlyProperty("noteCount", &PhNoteClipResource::noteCount)
      .meta(PhMeta::Description, "How many notes there are.")
      .readOnlyProperty("tracks", &PhNoteClipResource::tracks)
      .meta(PhMeta::Description, "Its tracks, one a line.");
}
