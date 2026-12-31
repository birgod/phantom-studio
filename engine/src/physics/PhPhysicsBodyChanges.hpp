#pragma once

#include "math/PhVector.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Bodies that nothing goes by, which come and go while the rest stays: what
// breaks. A backend that knows which they are need not build its world anew,
// and so start each joint and each contact in it anew.
class PH_API PhPhysicsBodyChanges {
public:
  struct Change {
    std::vector<std::string> gone;
    std::vector<size_t> come; // of the snapshot's
  };

  // From now on, that is what the backend has.
  void take(const PhPhysicsSceneSnapshot &snapshot);
  // Nothing where more is another than such bodies with their colliders and
  // shapes: also where one that stays has another shape or mass.
  std::optional<Change> since(const PhPhysicsSceneSnapshot &snapshot) const;

private:
  std::unordered_map<std::string, uint64_t> _bodies;
  // Those a joint or the like goes by.
  std::unordered_set<std::string> _tied;
  // The rest, without what a backend takes up as it goes.
  struct Others {
    int filter = 0;
    std::vector<PhPhysicsMaterialDesc> materials;
    std::vector<PhPhysicsJointDesc> joints;
    std::vector<PhPhysicsActuatorDesc> actuators;
    std::vector<PhPhysicsTendonDesc> tendons;
    std::vector<PhPhysicsJointCouplingDesc> couplings;

    explicit Others(const PhPhysicsSceneSnapshot &snapshot);
    Others() = default;
    bool operator==(const Others &) const = default;
  };
  Others _others;
  bool _isKnown = false;
};

// The hits of a step, or of several: those of the same two bodies at about the
// same place are one.
class PH_API PhPhysicsHits {
public:
  // `impulse` as on `body`.
  void add(std::string_view body, std::string_view other,
           const PhVector3f &point, const PhVector3f &impulse);
  // Appends them, and starts again.
  void take(std::vector<PhPhysicsHit> &out);
  void clear();

private:
  // Farther apart they are two.
  static constexpr float kPlace = 0.05f;
  std::vector<PhPhysicsHit> _hits;
  std::vector<float> _weights; // of each point
  std::unordered_map<std::string, std::vector<size_t>> _of;
};
