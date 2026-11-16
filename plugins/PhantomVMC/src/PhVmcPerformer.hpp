#pragma once

#include <device/sensor/PhSensor.hpp>
#include <kinematics/PhHumanoid.hpp>
#include <network/PhOsc.hpp>

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

// What a VMC performer app says about its avatar, gathered into a body.
//
// The performer (VSeeFace, Warudo, VirtualMotionCapture) sends, every frame,
// its avatar's root (/VMC/Ext/Root/Pos) and each humanoid bone
// (/VMC/Ext/Bone/Pos), as Unity has them: a bone's position and rotation in
// its parent bone, Unity's axes -- x right, y up, z forward, left handed,
// metres -- which are the engine's. The bones come by Unity's HumanBodyBones
// names, VRM 0.x's; those are VRM 1.0's but for the thumb, which Unity counts
// from its proximal bone and VRM 1.0 from its metacarpal.
//
// At rest a VRM avatar's bones are unturned (VRM normalises them), so the rest
// here is every bone unturned at its offset from its parent -- the avatar's
// T-pose. An avatar whose bones are not (a VRM 1.0 avatar a performer does not
// normalise) is calibrated instead: stood in a T-pose, calibrate() takes that
// as the rest.
//
// Besides the body: its expressions (/VMC/Ext/Blend/Val, a weight by name,
// taken up all together on /VMC/Ext/Blend/Apply), and where the performer's
// devices are -- head-mounted display, controllers, trackers (/VMC/Ext/Hmd,
// Con, Tra/Pos by serial) and its camera (/VMC/Ext/Cam) -- in its world.
class PhVmcPerformer {
public:
  // Takes one message in. True when it moved a bone or the root.
  bool apply(const PhOscMessage &message);

  bool hasBody() const;
  // The body as a Skeleton sensor's frame: VRM 1.0's names, each bone's
  // parent the nearest bone above it the avatar has, positions and rotations
  // in the performer's world.
  PhSkeletonFrame frame();
  // The rest becomes the body as it is now.
  void calibrate();
  void clear();

  // The expressions applied last, once after each /VMC/Ext/Blend/Apply.
  std::optional<std::map<std::string, float>> takeExpressions();
  // Where the devices are, as a skeleton of unparented joints ("HMD",
  // "Controller <serial>", "Tracker <serial>", "Camera"), once after any
  // moved.
  std::optional<PhSkeletonFrame> takeTrackers();

  // HumanBodyBones' name -> VRM 1.0's bone.
  static std::optional<PhHumanoidBone> boneOf(std::string_view unityName);

private:
  struct Local {
    bool present = false;
    PhVector3f position = PhVector3f::Zero();
    PhQuaternionf rotation = PhQuaternionf::Identity();
  };
  std::array<Local, kPhHumanoidBoneCount> _bones{};
  Local _root{true};
  std::shared_ptr<const std::vector<PhSkeletonJoint>> _joints;
  std::array<int, kPhHumanoidBoneCount> _jointOf{};
  // Taken by calibrate(): the rest in the performer's world.
  std::shared_ptr<std::vector<PhSkeletonJoint>> _calibrated;
  bool _changed = true;
  std::map<std::string, float> _blend;
  std::optional<std::map<std::string, float>> _applied;
  std::map<std::string, Local> _trackers;
  std::shared_ptr<const std::vector<PhSkeletonJoint>> _trackerJoints;
  bool _trackersMoved = false;
};
