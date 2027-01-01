#pragma once

#include "core/PhRef.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "physics/PhCollisionShapeSize.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhSerialPlaces.hpp"
#include "scene/PhTreeChanges.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class PhActuatorComponent3d;
class PhColliderComponent3d;
class PhCollisionShapeResource;
class PhComponent;
class PhJointComponent3d;
class PhJointCouplingComponent3d;
class PhManyBodies3d;
class PhNode3d;
class PhPhysicsMaterialResource;
class PhPhysicsWorldComponent3d;
class PhRigidBodyComponent3d;
class PhScene3d;
class PhSimulatedShape3d;
class PhTactileSensorComponent3d;
class PhTendonComponent3d;

// What a scene tells a physics world, kept from one step to the next: the tree
// is gone through again only once something with physics came, left, or was
// switched on or off. In between, each body and collider that was found and has
// changed since (PhObjectChanges) says what it is by now, where it said so
// before: what lies still costs nothing.
class PH_API PhPhysicsReader3d {
public:
  PhPhysicsReader3d();
  ~PhPhysicsReader3d();
  PhPhysicsReader3d(const PhPhysicsReader3d &) = delete;
  PhPhysicsReader3d &operator=(const PhPhysicsReader3d &) = delete;

  // `world` as it is now, `seconds` after the last time. ⚠️ The one returned
  // before is written over: whoever reads it on another thread has to be done.
  const std::shared_ptr<PhPhysicsSceneSnapshot> &
  read(const PhScene3d &scene, const PhPhysicsWorldComponent3d &world,
       double seconds = 0.0);

  // Someone else changed what was read: the next time all is told anew.
  void forget();

  // Those that a Kill among their forces had reached as they were read last
  // are gone from now on: a node is switched off, and a copy is no more until
  // its Copy Bodies starts anew.
  void endReached();

private:
  struct Told;
  struct BodyAt {
    PhRigidBodyComponent3d *body = nullptr;
    PhNode3d *node = nullptr;
    PhMatrix4f world;
    uint64_t authored = 0; // PhRigidBodyComponent3d::authoredRevision
    uint32_t forces = 0;   // the mask of them
    // How many times as large what is in its frame is, which itself has no
    // scale; what the nodes say of that, all together; and how often that was
    // another.
    PhVector3f scale{1.0f, 1.0f, 1.0f};
    PhVector3f said{1.0f, 1.0f, 1.0f};
    uint64_t scaled = 0;
    // Its colliders are among these, before the last.
    uint32_t collider = 0, lastCollider = 0;
  };
  struct ColliderAt {
    PhColliderComponent3d *collider = nullptr;
    PhNode3d *node = nullptr;
    int body = -1;         // in _bodies
    uint64_t place = 0;    // what its transform was worked out of
    PhTransformf local;    // that, in its body's frame; as scale, its size
    uint64_t shape = 0;    // PhObject::serial
    uint64_t material = 0; // the same
    // Which of the shapes and materials it is the one to tell of.
    int tellsShape = -1;
    int tellsMaterial = -1;
  };
  struct ShapeAt {
    PhCollisionShapeResource *shape = nullptr; // held by who tells of it
    PhVector3f size{1.0f, 1.0f, 1.0f};         // times its own
    uint64_t serial = 0;                       // PhObject::serial
    PhCollisionShapeSize sized;
    int another = -1;   // of _shapes: the same one in another size
    uint32_t users = 0; // of _colliders
    // A mesh or a ground may become another without a word of the shape.
    bool isSilent = false;
  };
  // Of a node, what is where it is by it: from the first until before the last.
  struct Under {
    uint64_t node = 0; // PhObject::serial
    uint32_t body = 0, lastBody = 0;
    uint32_t collider = 0, lastCollider = 0;
  };
  // What an object that changed is to physics.
  struct Role {
    enum class Kind : uint8_t {
      Node,
      Body,
      Collider,
      Shape,
      Material,
      Settings
    };
    Kind kind = Kind::Node;
    uint32_t at = 0; // in the list of its kind
  };
  // Those of a list that are to be told of.
  struct Due {
    std::vector<uint32_t> which;
    std::vector<char> isIn;

    void start(size_t count, bool isAll);
    void add(uint32_t at) {
      if (!std::exchange(isIn[at], 1))
        which.push_back(at);
    }
  };
  struct CopiesAt {
    PhManyBodies3d *copies = nullptr;
    PhRigidBodyComponent3d *body = nullptr; // null when it takes no part
    PhNode3d *node = nullptr;
    std::vector<PhColliderComponent3d *> colliders;
  };
  struct SensorAt {
    PhTactileSensorComponent3d *sensor = nullptr;
    PhNode3d *node = nullptr;
    int body = -1; // in _bodies
  };
  struct SoftAt {
    PhSimulatedShape3d *soft = nullptr;
    PhNode3d *node = nullptr;
    uint64_t described = 0; // what it said of that
    // Which of the snapshot's it is, or -1 when there is nothing of it.
    int at = -1;
  };
  struct JointAt {
    PhJointComponent3d *joint = nullptr;
    PhRigidBodyComponent3d *body = nullptr;
  };

  bool isOther(const PhScene3d &scene);
  void find(const PhScene3d &scene);
  void findUnder(PhNode3d &node, int body,
                 const PhPhysicsWorldComponent3d *world);
  static bool takeScale(BodyAt &at);
  void takeScales();
  bool takePlace(ColliderAt &at) const;
  bool takeSize(const ColliderAt &at);
  bool tell(const PhScene3d &scene, bool isNew);
  void tellWorld(const PhScene3d &scene, Told &told);
  void takeChanges(Told &told);
  void noteRoles();
  void tellBodies(Told &told);
  bool tellColliders(Told &told);
  void tellShapes(Told &told);
  void addSettings(Told &told);
  void tellOthers(Told &told);
  void tellSoft(Told &told);
  void describeSoft(const std::vector<char> &isDue);
  void tellCopies();
  void tellForces(const PhScene3d &scene);
  void measure();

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
  std::vector<PhPhysicsMaterialResource *> _materials;
  std::vector<Under> _under;

  // What changed anywhere since the last time, and which of the above that is.
  uint64_t _changesUntil = 0;
  bool _isToldOfAll = false;
  std::vector<uint64_t> _changed;
  bool _hasRoles = false; // made when they are first asked for
  PhSerialPlaces _roleOf;
  std::vector<Role> _roles;
  Due _dueBodies, _dueColliders, _dueShapes, _dueMaterials;
  std::vector<CopiesAt> _copies;
  std::vector<PhPhysicsJointDesc> _copyJoints; // those among them
  std::vector<SensorAt> _sensors;
  std::vector<JointAt> _joints;
  std::vector<std::pair<PhActuatorComponent3d *, PhNode3d *>> _actuators;
  std::vector<PhTendonComponent3d *> _tendons;
  std::vector<PhJointCouplingComponent3d *> _couplings;
  std::vector<SoftAt> _soft;
  uint64_t _settings = 0;     // what the settings of all of them add up to
  uint64_t _bodySettings = 0; // of that, bodies, colliders and materials
  uint64_t _renames = 0;      // PhObjectRegistry::renames

  // Of those that the scene's forces move: which bodies, and by which forces.
  struct Moved {
    size_t first = 0;
    size_t count = 0;
    uint32_t mask = 0;
    PhNode3d *node = nullptr;
    PhManyBodies3d *copies = nullptr; // null: they go as the node does
  };
  std::vector<Moved> _moved;
  size_t _movedBodies = 0; // of those, before the copies
  // What the bodies bring of a medium of their own.
  float _density = 0.0f;
  float _viscosity = 0.0f;
  // How far each body reaches along its own axes, and the structure it was
  // measured at.
  std::vector<PhVector3f> _reaches;
  uint64_t _measured = 0;
  // Where each force was the step before.
  std::unordered_map<uint64_t, PhMatrix4f> _forces;
  double _seconds = 0.0;
  std::vector<PhRef<PhNode3d>> _reached;
  std::vector<std::pair<PhRef<PhComponent>, std::string>> _reachedCopies;
  bool _isAfloat = false; // in water, the last time
};
