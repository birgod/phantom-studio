#pragma once

#include "core/PhRef.hpp"
#include "math/PhTransform.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhSerialPlaces.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

class PhNode3d;
class PhRigidBodyComponent3d;
class PhScene3d;

// Puts what a physics world worked out back on a scene's nodes, and shows its
// bodies on their way from one result to the next. The nodes are those of the
// step before, as long as it is the same bodies that come back. A body that
// lies still is not gone to, until it, or what it is under, is changed by
// someone (PhObjectChanges).
class PH_API PhPhysicsWriter3d {
public:
  // The nodes, as the result has them.
  void apply(PhScene3d &scene, const PhPhysicsWriteBack &result);
  // Of the result applied last: from now on that is where the bodies go to.
  // `simTime` is how long was simulated up to it; `now` counts `frequency` to
  // a second.
  void take(const PhPhysicsWriteBack &result, double simTime, uint64_t now,
            double frequency);
  // Puts the bodies where they are by now, between the last two results.
  void present(PhScene3d &scene, uint64_t now, double frequency);
  // Nothing is under way any more.
  void rest();

  // Puts a node, whose parent is where it belongs, at a place in the world. The
  // scale stays.
  static void place(PhNode3d &node, const PhTransformf &worldPose);
  static size_t depthOf(const PhNode3d &node);

private:
  static constexpr uint32_t kNone = ~0u;

  // From the result before to the last one.
  struct Way {
    double prevSimTime = 0.0;
    double currSimTime = 0.0;
    double presentationSimTime = 0.0;
    double playbackRate = 0.0;
    uint64_t lastSampleTick = 0;
    uint64_t lastRenderTick = 0;
    bool hasPrev = false;

    // Another result, unless it is no newer.
    enum class Taken { First, Next, Old };
    Taken take(double resultSimTime, uint64_t now, double frequency);
    // How far to show it between the two, as time goes on.
    double advance(uint64_t now, double frequency);
  };
  // In the world. A PhTransformf is many times as large.
  struct Pose {
    PhVector3f position = PhVector3f::Zero();
    PhQuaternionf rotation = PhQuaternionf::Identity();
    explicit Pose(const PhTransformf &pose)
        : position(pose.position()), rotation(pose.rotation()) {}
    Pose() = default;
    bool operator==(const Pose &other) const {
      return position == other.position && rotation == other.rotation;
    }
    Pose towards(const Pose &other, float share) const;
  };
  // What a result says of a body.
  struct Said {
    Pose pose;
    PhVector3f linearVelocity = PhVector3f::Zero();
    PhVector3f angularVelocity = PhVector3f::Zero();
    bool hasTransform = false;
    bool isInWorld = false;
    bool hasVelocity = false;
    explicit Said(const PhPhysicsBodyWriteBack &body);
    Said() = default;
    bool operator==(const Said &other) const = default;
  };
  // One of the result.
  struct Name {
    std::string bodyId;
    std::string nodeId;
    // kNone when it is of a PhManyBodies3d, whose node stays where it is.
    uint32_t body = kNone;
  };
  struct Body {
    PhRef<PhNode3d> node;
    PhRef<PhRigidBodyComponent3d> rigid;
    bool isRigids = false;   // it is the body of `rigid`, not of another
    bool isNew = true;       // the two were found since the last result
    bool isMoved = false;    // not one that goes where its node says
    bool isUnderWay = false; // from `prev` to `curr`
    uint32_t place = kNone;
    Said said;
    Pose prev;
    Pose curr;
  };
  // A node that is a body's, or that has one under it. Good for as long as the
  // tree is the same.
  struct Place {
    PhNode3d *node = nullptr;
    PhRigidBodyComponent3d *rigid = nullptr; // of the body
    uint32_t above = kNone;                  // comes before it
    uint32_t body = kNone;
    uint32_t frame = kNone; // of one that has others under it
  };
  // From the world to a node.
  struct Frame {
    PhMatrix4f inverse;
    bool isKnown = false;
    bool isWorld = false; // the same
  };
  // Who is still to look at a place that changed.
  enum Due : uint8_t { ToApply = 1, ToPresent = 2, IsDue = 3 };

  void find(PhScene3d &scene, const PhPhysicsWriteBack &result);
  void findNodes(PhScene3d &scene);
  uint32_t placeOf(PhNode3d &node);
  void takeChanges();
  // Goes through the places, each after what it is under: put(body, isDue,
  // hasMoved) is told of those of a body whether that itself has changed, and
  // whether it may be elsewhere by that or by what is above, and says whether
  // it was put elsewhere.
  template <typename Put> void eachBody(Due due, const Put &put);
  // Whether it was elsewhere.
  bool put(const PhScene3d &scene, Body &body, const Pose &worldPose);
  static bool placeIn(PhNode3d &node, const PhVector3f &position,
                      const PhQuaternionf &rotation);
  // What the result says goes for it, too, now that it changed.
  void take(const PhScene3d &scene, Body &body);
  // Whether its place still holds what is there.
  bool isInPlace(const PhScene3d &scene) const;

  std::vector<Name> _names; // as the result has them
  // Those made one after the other come so in these, whatever order the result
  // has: they are neighbours in memory as well, and whoever asks what changed
  // goes to them in this order.
  std::vector<Body> _bodies;
  std::vector<Place> _places;
  std::vector<Frame> _frames;
  std::vector<uint8_t> _due;   // of the places
  std::vector<char> _hasMoved; // the same, in this pass
  // Of the nodes of the places, and after those of the rigid bodies.
  PhSerialPlaces _placeOf;
  std::vector<uint32_t> _rigidsAt; // the places of those
  std::vector<uint64_t> _changed;
  uint64_t _changesUntil = 0; // PhObjectChanges
  uint64_t _scene = 0;        // PhObject::serial
  uint64_t _tree = 0;         // PhTreeChanges::now
  uint64_t _renames = 0;      // PhObjectRegistry::renames
  bool _isUnderWay = false;
  Way _way;
  // Those of a PhManyBodies3d go together, by its id.
  std::unordered_map<std::string, Way> _copies;
};
