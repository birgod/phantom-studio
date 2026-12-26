#pragma once

#include "common/PhEditorApi.hpp"
#include <animation/PhAnimationClip.hpp>
#include <animation/PhTimeline.hpp>

#include <optional>

class PhAnimationHost;
class PhObject;
class PhScene;

// An animation clip as the Timeline panel shows it: a timeline with one
// Animation track for each object the clip moves, holding its keys from the
// start. A track's `name` is the object's part of the clip's paths, and
// `target` the object that finds here, empty when there is none.
namespace PhClipTimeline {

// `host` plays it; null when it moves nothing itself (a graph's node outputs
// its values), and then it is one track. The host's own node comes first, keyed
// or not.
PH_EDITOR_API PhTimeline of(const PhAnimationClip &clip,
                            const PhAnimationHost *host);

// That, for an edit of its keys: where the clip's length is set each track's
// animation has it too, and so becomes longer for a key that is put past it
// (PhTimelineClip::reachTo).
PH_EDITOR_API PhTimeline toEdit(const PhAnimationClip &clip,
                                const PhAnimationHost *host);

// The clip that `edited` says, an edit of toEdit(`clip`, `host`): the keys, the
// length, a track pointed at another object, or one put after them for an
// object of its own (objectTrack). A length that is set and that the edit left
// alone reaches as far as a track has become long. None for what a clip cannot
// hold: a track away, a clip moved along, an object the host's paths do not
// reach or that another track is for.
PH_EDITOR_API std::optional<PhAnimationClip> edited(const PhAnimationClip &clip,
                                                    const PhAnimationHost *host,
                                                    PhScene &scene,
                                                    const PhTimeline &edited);

// The track for `object`, put after the others when there is none; -1 when no
// path of the host's reaches it.
PH_EDITOR_API int objectTrack(PhTimeline &timeline, const PhAnimationHost &host,
                              const PhObject &object);

} // namespace PhClipTimeline
