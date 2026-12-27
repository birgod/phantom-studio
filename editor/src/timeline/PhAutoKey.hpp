#pragma once

#include <command/PhCommandFollower.hpp>

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

// Makes keys of what is edited: a property of something that the timeline aimed
// at animates (PhTimelineOwner::reaches) is keyed where the playhead stands,
// in the same step to undo. Whatever edits it -- the panel, a handle on the
// canvas, a paste -- as long as it is a command that says so
// (PhCommand::forEachEdit).
//
// The first key of a property away from the beginning has one there too, of
// what it was before: it goes from that to what it is now. Not while the
// timeline plays, where recording is what makes keys: an edit that is recorded
// in a scene that stands still is then none of the scene.
class PhAutoKey final : public PhCommandFollower {
public:
  struct Aim {
    std::string sceneId;
    std::string ownerId; // PhTimelineOwner::findOwner
    double time = 0.0;
    bool operator==(const Aim &) const = default;
  };
  // From any thread; nothing makes no keys.
  void aimAt(std::optional<Aim> aim);

  bool follows(PhObject &object, std::string_view property) override;
  std::unique_ptr<PhCommand> after(const PhCommand &done) override;

private:
  std::optional<Aim> aim() const;

  mutable std::mutex _mutex;
  std::optional<Aim> _aim;
};
