#pragma once

#include "core/PhRef.hpp"
#include "math/PhMatrix.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhTreeChanges.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

class PhActuatorComponent3d;
class PhColliderComponent3d;
class PhCopyBodiesComponent3d;
class PhDeformableComponent3d;
class PhJointComponent3d;
class PhJointCouplingComponent3d;
class PhNode3d;
class PhPhysicsWorldComponent3d;
class PhRigidBodyComponent3d;
class PhScene3d;
class PhTactileSensorComponent3d;
class PhTendonComponent3d;

// What a scene tells a physics world, kept from one step to the next: the tree
// is gone through again only once something with physics came, left, or was
// switched on or off. In between, each body and collider that was found says
// what it is by now, where it said so before.
class PH_API PhPhysicsReader3d {
public:
  PhPhysicsReader3d();
  ~PhPhysicsReader3d();
  PhPhysicsReader3d(const PhPhysicsReader3d &) = delete;
  PhPhysicsReader3d &operator=(const PhPhysicsReader3d &) = delete;

  // `world` as it is now. ⚠️ The one returned before is written over: whoever
  // reads it on another thread has to be done.
  const std::shared_ptr<PhPhysicsSceneSnapshot> &
  read(const PhScene3d &scene, const PhPhysicsWorldComponent3d &world);

  // Someone else changed what was read: the next time all is told anew.
  void forget();

private:
  struct Told;
  struct BodyAt {
    PhRigidBodyComponent3d *body = nullptr;
    PhNode3d *node = nullptr;
    PhMatrix4f world;
  };
  struct ColliderAt {
    PhColliderComponent3d *collider = nullptr;
    PhNode3d *node = nullptr;
    PhRigidBodyComponent3d *body = nullptr;
    PhNode3d *bodyNode = nullptr;
    uint64_t place = 0;    // what its transform was worked out of
    uint64_t shape = 0;    // PhObject::serial
    uint64_t material = 0; // the same
    // Which of the shapes and materials it is the one to tell of.
    int tellsShape = -1;
    int tellsMaterial = -1;
  };
  struct ShapeAt {
    uint64_t revision = 0;
    bool hasMesh = false;
  };
  struct CopiesAt {
    PhCopyBodiesComponent3d *copies = nullptr;
    PhRigidBodyComponent3d *body = nullptr; // null when it takes no part
    PhNode3d *node = nullptr;
    std::vector<PhColliderComponent3d *> colliders;
  };
  struct SensorAt {
    PhTactileSensorComponent3d *sensor = nullptr;
    PhNode3d *node = nullptr;
    PhRigidBodyComponent3d *body = nullptr;
    PhNode3d *bodyNode = nullptr;
  };
  struct JointAt {
    PhJointComponent3d *joint = nullptr;
    PhRigidBodyComponent3d *body = nullptr;
  };

  bool isOther(const PhScene3d &scene);
  void find(const PhScene3d &scene);
  void findUnder(PhNode3d &node, PhRigidBodyComponent3d *body,
                 PhNode3d *bodyNode, const PhPhysicsWorldComponent3d *world);
  bool tell(const PhScene3d &scene, bool isNew);
  void tellWorld(const PhScene3d &scene, Told &told);
  void tellBodies(Told &told);
  bool tellColliders(Told &told);
  void tellOthers(Told &told);
  void tellCopies();
  void tellForces(const PhScene3d &scene);

  std::shared_ptr<PhPhysicsSceneSnapshot> _snapshot;
  const PhPhysicsWorldComponent3d *_world = nullptr;
  const PhPhysicsWorldComponent3d *_default = nullptr;
  uint64_t _scene = 0; // PhObject::serial; 0 when all is to be found anew
  uint64_t _tree = 0;
  uint64_t _state = 0;
  std::vector<PhTreeChange> _changes;
  // The nodes that have anything to do with physics, and those above them.
  std::unordered_set<uint64_t> _nodes;

  std::vector<BodyAt> _bodies;
  std::vector<ColliderAt> _colliders;
  std::vector<ShapeAt> _shapes;
  size_t _materials = 0;
  std::vector<CopiesAt> _copies;
  std::vector<SensorAt> _sensors;
  std::vector<JointAt> _joints;
  std::vector<std::pair<PhActuatorComponent3d *, PhNode3d *>> _actuators;
  std::vector<PhTendonComponent3d *> _tendons;
  std::vector<PhJointCouplingComponent3d *> _couplings;
  std::vector<PhDeformableComponent3d *> _deformables;
  uint64_t _settings = 0; // what the settings of all of them add up to
  uint64_t _renames = 0;  // PhObjectRegistry::renames

  // Of those that the scene's forces move: which bodies, and by which forces.
  struct Moved {
    size_t first = 0;
    size_t count = 0;
    uint32_t mask = 0;
  };
  std::vector<Moved> _moved;
  std::vector<std::pair<size_t, const PhDeformableComponent3d *>> _movedSoft;
};
