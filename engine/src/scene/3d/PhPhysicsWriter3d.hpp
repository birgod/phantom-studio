#pragma once

#include "core/PhRef.hpp"
#include "math/PhTransform.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

class PhNode3d;
class PhRigidBodyComponent3d;
class PhScene3d;

// Puts what a physics world worked out back on a scene's nodes, and shows its
// bodies on their way from one result to the next. The nodes are those of the
// step before, as long as it is the same bodies that come back.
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
  struct Body {
    std::string bodyId;
    std::string nodeId;
    bool isCopy = false; // of a Copy Bodies, whose node stays where it is
    PhRef<PhNode3d> node;
    PhRef<PhRigidBodyComponent3d> rigid;
    bool isRigids = false; // it is the body of `rigid`, not of another
    size_t depth = 0;
    Way way;
    Pose prev;
    Pose curr;
  };

  void find(PhScene3d &scene, const PhPhysicsWriteBack &result);
  void findNodes(PhScene3d &scene);
  static void place(PhNode3d &node, const Pose &worldPose);
  static void placeIn(PhNode3d &node, const PhVector3f &position,
                      const PhQuaternionf &rotation);
  // Null for one that goes where its node says.
  static PhNode3d *movedNode(const Body &body);

  std::vector<Body> _bodies;    // as the result has them
  std::vector<uint32_t> _order; // each after what it is under
  uint64_t _scene = 0;          // PhObject::serial
  uint64_t _tree = 0;           // PhTreeChanges::now
  uint64_t _renames = 0;        // PhObjectRegistry::renames
  bool _isUnderWay = false;
  // Those of a Copy Bodies go together, by its id.
  std::unordered_map<std::string, Way> _copies;
};
