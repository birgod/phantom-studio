#include "timeline/PhClipTimeline.hpp"

#include <animation/PhAnimationBinding.hpp>
#include <core/PhObject.hpp>
#include <scene/PhAnimationHost.hpp>
#include <scene/PhScene.hpp>

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace PhClipTimeline {

namespace {

PhTimelineTrack &addTrack(PhTimeline &timeline, const std::string &nodePath,
                          const PhObject *object) {
  PhTimelineTrack &track =
      timeline.addTrack(PhTimelineTrackKind::Animation, nodePath);
  track.target = object ? object->id() : std::string();
  track.clips.emplace_back();
  return track;
}

// The part of a clip's path after the object's.
std::string propertyPathOf(const std::string &path,
                           const std::string &nodePath) {
  return path.starts_with(nodePath + ":") ? path.substr(nodePath.size() + 1)
                                          : path;
}

} // namespace

PhTimeline of(const PhAnimationClip &clip, const PhAnimationHost *host) {
  PhTimeline timeline;
  timeline.setDuration(clip.duration());
  timeline.setFrameRate(clip.frameRate());
  if (!host) {
    addTrack(timeline, {}, nullptr).clips[0].animation.setTracks(clip.tracks());
    return timeline;
  }

  std::vector<std::string> nodePaths{std::string()};
  std::vector<std::vector<PhAnimationTrack>> keyed(1);
  for (const PhAnimationTrack &track : clip.tracks()) {
    const std::string nodePath(PhAnimationBinding(track.path(), "").nodePath());
    size_t row = 0;
    while (row < nodePaths.size() && nodePaths[row] != nodePath)
      ++row;
    if (row == nodePaths.size()) {
      nodePaths.push_back(nodePath);
      keyed.emplace_back();
    }
    PhAnimationTrack own = track;
    own.setPath(propertyPathOf(track.path(), nodePath));
    keyed[row].push_back(std::move(own));
  }
  const PhAnimationNodeFinder find = host->nodeFinder();
  for (size_t row = 0; row < nodePaths.size(); ++row)
    addTrack(timeline, nodePaths[row], find(nodePaths[row]))
        .clips[0]
        .animation.setTracks(std::move(keyed[row]));
  return timeline;
}

PhTimeline toEdit(const PhAnimationClip &clip, const PhAnimationHost *host) {
  PhTimeline timeline = of(clip, host);
  auto tracks = timeline.tracks();
  for (PhTimelineTrack &track : tracks)
    track.clips[0].animation.setDuration(clip.duration());
  timeline.setTracks(std::move(tracks));
  return timeline;
}

std::optional<PhAnimationClip> edited(const PhAnimationClip &clip,
                                      const PhAnimationHost *host,
                                      PhScene &scene,
                                      const PhTimeline &edited) {
  const PhTimeline before = of(clip, host);
  const auto &tracks = edited.tracks();
  if (tracks.size() < before.tracks().size())
    return std::nullopt;

  std::vector<PhAnimationTrack> all;
  std::set<std::string> taken;
  double length = edited.duration();
  for (size_t i = 0; i < tracks.size(); ++i) {
    const PhTimelineTrack &track = tracks[i];
    const bool isNew = i >= before.tracks().size();
    if (track.clips.size() != 1 || track.clips[0].start != 0.0 ||
        (isNew && track.target.empty()))
      return std::nullopt;
    std::string nodePath = track.name;
    if (host && (isNew || track.target != before.tracks()[i].target)) {
      const PhObject *object = scene.findObjectById(track.target);
      const auto path = object ? host->pathOf(*object) : std::nullopt;
      if (!path)
        return std::nullopt;
      nodePath = *path;
    }
    const PhAnimationClip &animation = track.clips[0].animation;
    // One put there for the edit has no length, and is as long as its keys.
    if (clip.duration() > 0.0 && edited.duration() == clip.duration())
      length = std::max(length, animation.effectiveDuration());
    const auto &keyed = animation.tracks();
    // The host's own track is there without a key, and in nobody's way.
    if (!keyed.empty() && !taken.insert(nodePath).second)
      return std::nullopt;
    for (PhAnimationTrack own : keyed) {
      if (!nodePath.empty())
        own.setPath(nodePath + ":" + own.path());
      all.push_back(std::move(own));
    }
  }
  PhAnimationClip out = clip;
  out.setTracks(std::move(all));
  out.setDuration(length);
  return out;
}

int objectTrack(PhTimeline &timeline, const PhAnimationHost &host,
                const PhObject &object) {
  const auto path = host.pathOf(object);
  if (!path)
    return -1;
  const auto &tracks = timeline.tracks();
  for (size_t i = 0; i < tracks.size(); ++i)
    if (tracks[i].name == *path)
      return static_cast<int>(i);
  addTrack(timeline, *path, &object);
  return static_cast<int>(timeline.tracks().size()) - 1;
}

} // namespace PhClipTimeline
