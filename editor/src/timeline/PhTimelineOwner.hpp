#pragma once

#include <animation/PhTimeline.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <QString>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhAnimationClipResource;
class PhAnimationHost;
class PhAnimationPreview;
class PhObject;
class PhScene;
class PhTimelineResource;

// What the Timeline panel edits, its owner, is one of two things: a Timeline
// component's timeline, or the animation clip of something that plays one -- an
// Animation component, a graph's Animation node -- shown as a timeline
// (PhClipTimeline), so the same rows, keys and curves edit both. All of it on
// the thread of the owner's scene.
namespace PhTimelineOwner {

bool isTimeline(PhObject *obj);
bool playsClips(PhObject *obj);

struct Selected {
  std::string objectId;
  // What was shown until then.
  std::string ownerId;
  // What else is selected.
  std::vector<std::string> otherIds;
};
// The owner behind a selection: the object itself when it is one, otherwise
// the selected node's first Timeline component, its Animation, or that of the
// nearest node above it: what is under an animated node is animated there. Else
// a Timeline elsewhere that animates the node, the one shown before others --
// and before its Animation, for as long as it records. Of several that are
// selected that of the active one, or else of another.
PhObject *findOwner(PhScene &scene, const Selected &selected);

// Whether `owner` can animate `object`, or does: a Timeline what it is on and
// each node something of which it has a track for, whatever of that; an
// Animation what its paths reach. Not itself.
bool reaches(PhScene &scene, PhObject *owner, PhObject &object);

// Of the tracks of a Timeline for `object` the one that has keys at `path`, or
// else the first; -1 when there is none.
int trackOf(const PhTimeline &timeline, const PhObject &object,
            const std::string &path);
// The track `owner`, whose timeline that is, has or is given for the keys of
// `object`; -1 when it cannot reach it.
int trackFor(PhTimeline &timeline, PhObject *owner, PhObject &object,
             const std::string &path);

// The clip shown of one that plays them: the one it is at, or else its first.
std::shared_ptr<PhAnimationClipResource> clipOf(PhObject *obj);
// Those an Animation can play, the ones within its blend spaces among them.
std::vector<std::shared_ptr<PhAnimationClipResource>>
clipsOf(const PhAnimationHost &host);
// The asset a Timeline component plays in place of its own.
std::shared_ptr<PhTimelineResource> timelineAssetOf(PhObject *obj);
// A clip that came with a model is made again from its file each time: what
// would be keyed in it would be gone.
bool isImported(const PhAnimationClipResource &clip);
// Whether there is a timeline or a clip to show of it.
bool hasShown(PhObject *owner);

// The timeline as the panel shows it: a Timeline component's (the one that
// plays), or a clip's.
PhTimeline timelineOf(PhObject *owner);
// What is to be set for the owner to have what `edit` makes of its timeline;
// nothing when that says that it changed nothing. A timeline is taken whole, by
// the asset when one plays; a clip takes back its length, or its keys and with
// them the length when one was put past it.
using Edit = std::function<bool(PhScene &, PhTimeline &)>;
std::vector<PhScenePropertyEdit> edited(PhScene &scene, PhObject *owner,
                                        const Edit &edit);

// Puts the scene where that time of it is: for good, but in a scene that stands
// still, which only shows it (PhAnimationPreview).
void scrub(PhObject *owner, double time);
bool canPreview(PhObject *owner);
// The one showing `owner`, null when none does.
PhAnimationPreview *previewOf(PhObject *owner);
// Whatever is shown in `scene` plays on no longer, and the scene is as it was.
void endPreview(PhScene &scene);
bool playingOf(PhObject *owner);
bool recordingOf(PhObject *owner);
double timeOf(PhObject *owner);
// A Timeline component loops itself; a clip says whether it does.
bool loopOf(PhObject *owner);

// The node a component is on; the object itself when it is none.
PhObject *nodeOf(PhObject *obj);
// What a person calls an object: a component by the node it sits on.
QString displayName(PhObject *obj);
// "Renderer", of RendererComponent3d.
QString componentName(const PhObject &component);
// What an Animation track's target is called: a node by its name, a component
// by its node's and its type's ("Cube › Renderer").
QString targetName(PhObject *obj);

} // namespace PhTimelineOwner
