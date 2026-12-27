#include "resource/animation/PhAnimationClipResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>

PhAnimationClipResource::PhAnimationClipResource()
    : _clip(std::make_shared<const PhAnimationClip>()) {}

void PhAnimationClipResource::setClip(PhAnimationClip clip) {
  _clip.set(std::make_shared<const PhAnimationClip>(std::move(clip)));
  markDirty();
  for (const char *property : {"tracks", "duration", "frameRate", "loop"})
    notifyPropertyChanged(property);
}

template <typename Edit>
void PhAnimationClipResource::edit(const char *property, Edit &&change) {
  auto edited = std::make_shared<PhAnimationClip>(*clip());
  change(*edited);
  _clip.set(std::move(edited));
  markDirty();
  notifyPropertyChanged(property);
}

void PhAnimationClipResource::setTracks(std::vector<PhAnimationTrack> tracks) {
  edit("tracks",
       [&](PhAnimationClip &clip) { clip.setTracks(std::move(tracks)); });
}

void PhAnimationClipResource::setDuration(double seconds) {
  seconds = std::max(seconds, 0.0);
  if (seconds != duration())
    edit("duration",
         [seconds](PhAnimationClip &clip) { clip.setDuration(seconds); });
}

void PhAnimationClipResource::setFrameRate(PhFrameRate rate) {
  if (rate != frameRate())
    edit("frameRate",
         [rate](PhAnimationClip &clip) { clip.setFrameRate(rate); });
}

void PhAnimationClipResource::setLoop(bool loop) {
  if (loop != this->loop())
    edit("loop", [loop](PhAnimationClip &clip) { clip.setLoop(loop); });
}

PH_REGISTRATION {
  PhType<PhAnimationClipResource>("AnimationClipResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Animation")
      .typeMeta(PhMeta::Description,
                "How the node that plays it and what is under it move. Keyed "
                "in the Timeline panel, on a node that plays it.")
      .constructor<>()
      .base<PhAnimationResource>()
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::Extensions, "anim")
      .typeMeta(PhMeta::AssetIcon, "keyframes")
      .typeMeta(PhMeta::AssetColor, "#c586c0")
      .typeMeta(PhMeta::AssetEditor, "timeline")
      .property("tracks", &PhAnimationClipResource::tracks,
                &PhAnimationClipResource::setTracks)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The keys of each property, by its path from the node that plays "
            "the clip: \"position\", \"Body/Head:rotation\", "
            "\"Body#RendererComponent:opacity\".")
      .property("loop", &PhAnimationClipResource::loop,
                &PhAnimationClipResource::setLoop)
      .meta(PhMeta::Description, "Begin again at the end.")
      .property("duration", &PhAnimationClipResource::duration,
                &PhAnimationClipResource::setDuration)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How long it is set to be; 0 is up to the last key.")
      .property("frameRate", &PhAnimationClipResource::frameRate,
                &PhAnimationClipResource::setFrameRate)
      .readOnlyProperty("length", &PhAnimationClipResource::length)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How long it plays.");
}
