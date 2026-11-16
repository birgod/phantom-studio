#pragma once

#include <core/PhColor.hpp>
#include <math/PhVector.hpp>

#include <map>
#include <optional>
#include <string>
#include <vector>

// A URDF robot as the file states it: ROS's frames and units, nothing resolved
// or converted. Parsing and building the scene are kept apart so the same
// model can come from a file, a /robot_description string or xacro's output.

// <origin xyz rpy>: a translation, then fixed-axis roll, pitch, yaw.
struct PhUrdfPose {
  PhVector3f xyz = PhVector3f::Zero();
  PhVector3f rpy = PhVector3f::Zero();
};

struct PhUrdfGeometry {
  enum class Type { None, Box, Cylinder, Sphere, Mesh };
  Type type = Type::None;
  PhVector3f size = PhVector3f::Zero();  // box, full lengths
  float radius = 0.0f;                   // cylinder, sphere
  float length = 0.0f;                   // cylinder, along z
  std::string filename;                  // mesh, as written (package://...)
  PhVector3f scale = PhVector3f::Ones(); // mesh
};

struct PhUrdfMaterial {
  std::string name;
  std::optional<PhColor> color;
  std::string texture; // as written
};

struct PhUrdfVisual {
  std::string name;
  PhUrdfPose origin;
  PhUrdfGeometry geometry;
  // The material this visual names, looked up in PhUrdfRobot::materials. A
  // visual that defines one inline names it too (or gets a generated name).
  std::string material;
};

struct PhUrdfCollision {
  std::string name;
  PhUrdfPose origin;
  PhUrdfGeometry geometry;
};

struct PhUrdfInertial {
  PhUrdfPose origin; // the centre of mass, and the frame the tensor is in
  float mass = 0.0f;
  float ixx = 0.0f, ixy = 0.0f, ixz = 0.0f;
  float iyy = 0.0f, iyz = 0.0f;
  float izz = 0.0f;
};

struct PhUrdfLink {
  std::string name;
  std::optional<PhUrdfInertial> inertial;
  std::vector<PhUrdfVisual> visuals;
  std::vector<PhUrdfCollision> collisions;
};

struct PhUrdfJoint {
  enum class Type { Fixed, Revolute, Continuous, Prismatic, Floating, Planar };
  std::string name;
  Type type = Type::Fixed;
  std::string parent;
  std::string child;
  // The child link's frame in the parent's, at a coordinate of zero.
  PhUrdfPose origin;
  PhVector3f axis = PhVector3f::UnitX(); // in the child's frame
  bool hasLimit = false;
  float lower = 0.0f;
  float upper = 0.0f;
  float effort = 0.0f;
  float velocity = 0.0f;
  float damping = 0.0f;
  float friction = 0.0f;
  // <mimic>: this joint = multiplier * mimicked + offset.
  std::string mimic;
  float mimicMultiplier = 1.0f;
  float mimicOffset = 0.0f;
};

struct PhUrdfRobot {
  std::string name;
  std::vector<PhUrdfLink> links;
  std::vector<PhUrdfJoint> joints;
  std::map<std::string, PhUrdfMaterial> materials;

  const PhUrdfLink *findLink(const std::string &name) const;
  // The joint whose child this link is; null for a root.
  const PhUrdfJoint *parentJoint(const std::string &link) const;
  // Links no joint has as a child. A well-formed robot has exactly one.
  std::vector<const PhUrdfLink *> rootLinks() const;
};

// Parses URDF text. False with the reason in `error` when it is not a <robot>
// or a joint names a link that is not there; what the scene cannot use
// (transmissions, gazebo tags) is not an error and is left out.
bool parseUrdf(const std::string &xml, PhUrdfRobot &robot,
               std::string *error = nullptr);
bool loadUrdfFile(const std::string &path, PhUrdfRobot &robot,
                  std::string *error = nullptr);

// Whether the file's root element is <robot>: cheap, for importers deciding
// whether a file is theirs.
bool looksLikeUrdf(const std::string &path);
