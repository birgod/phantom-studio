#include <physics/PhPhysicsWorld.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include PH_USD_PROVIDER_HEADER
#include "PhUsdTestFiles.hpp"

#include <cmath>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// What a file says of its bodies, played by a physics backend: built once for
// each (PH_USD_PROVIDER). Where things come to rest is worked out from what
// UsdPhysics says, in the file's own frame, so that a turn or a side taken for
// the other shows.
namespace {

struct Frame {
  const char *name;
  const char *header;
  float unit; // of the file in a metre
  bool zUp;
};
const Frame kMetresYUp{"metres, Y up",
                       "(\n    metersPerUnit = 1\n    upAxis = \"Y\"\n)\n",
                       1.0f, false};
const Frame kCentimetresZUp{
    "centimetres, Z up", "(\n    metersPerUnit = 0.01\n    upAxis = \"Z\"\n)\n",
    100.0f, true};

std::string text(const PhVector3f &v) {
  return "(" + std::to_string(v.x()) + ", " + std::to_string(v.y()) + ", " +
         std::to_string(v.z()) + ")";
}

// A place in the engine, in metres in the file's frame.
PhVector3f inFile(const Frame &frame, const PhVector3f &at) {
  return frame.zUp ? PhVector3f(at.x(), at.z(), at.y())
                   : PhVector3f(at.x(), at.y(), -at.z());
}

std::string gravity(const Frame &frame, float metres) {
  return "def PhysicsScene \"Physics\"\n{\n"
         "    vector3f physics:gravityDirection = " +
         std::string(frame.zUp ? "(0, 0, -1)" : "(0, -1, 0)") +
         "\n    float physics:gravityMagnitude = " +
         std::to_string(metres * frame.unit) + "\n}\n";
}

// A bar half a metre long from the origin of its body along `along`, the end
// of it a node of its own. `placed` is where the body stands.
std::string arm(const Frame &frame, const PhVector3f &along,
                const std::string &placed) {
  const auto measured = [&](float a, float across) {
    PhVector3f v;
    for (int i = 0; i < 3; ++i)
      v[i] = (along[i] * a + (1.0f - std::abs(along[i])) * across) * frame.unit;
    return text(v);
  };
  PhVector3f half;
  for (int i = 0; i < 3; ++i)
    half[i] =
        (std::abs(along[i]) * 0.25f + (1.0f - std::abs(along[i])) * 0.05f) *
        frame.unit;
  return "def Xform \"Arm\" (\n    prepend apiSchemas = "
         "[\"PhysicsRigidBodyAPI\"]\n)\n{\n" +
         placed +
         "    def Cube \"Bar\" (\n        prepend apiSchemas = "
         "[\"PhysicsCollisionAPI\"]\n    )\n    {\n"
         "        double size = 2\n        double3 xformOp:translate = " +
         measured(0.25f, 0.0f) +
         "\n        float3 xformOp:scale = " + text(half) +
         "\n        uniform token[] xformOpOrder = [\"xformOp:translate\", "
         "\"xformOp:scale\"]\n    }\n"
         "    def Xform \"Tip\"\n    {\n        double3 xformOp:translate = " +
         measured(0.5f, 0.0f) +
         "\n        uniform token[] xformOpOrder = "
         "[\"xformOp:translate\"]\n    }\n}\n";
}

PhNode3d *find(const PhNode3d &node, const std::string &name) {
  for (PhNode3d *child : node.children()) {
    if (child->name() == name)
      return child;
    if (PhNode3d *found = find(*child, name))
      return found;
  }
  return nullptr;
}

// A file placed in a scene, and the backend that moves it.
class Played {
public:
  Played(const Frame &frame, const std::string &stage) : _frame(frame) {
    const std::string path = _files.usda("a.usda", frame.header + stage);
    if (!_model.loadFromFile(path))
      return;
    auto root = PhScene3dArchive::instantiateContainer(_model);
    if (!root)
      return;
    _scene.rootNode()->addChild(std::move(root));
    const PhPhysicsSceneSnapshot snapshot = _scene.buildPhysicsSnapshot();
    _world = _provider.createWorld(snapshot.world);
    if (_world)
      _world->rebuild(snapshot);
  }

  explicit operator bool() const { return _world != nullptr; }

  void play(double seconds) {
    const int steps = static_cast<int>(std::lround(seconds * 240.0));
    for (int i = 0; i < steps; ++i)
      _world->step(1.0 / 240.0);
    PhPhysicsWriteBack moved;
    _world->writeBack(moved);
    std::vector<std::pair<std::string, PhTransformf>> poses;
    for (const auto &body : moved.bodies)
      if (body.hasTransform)
        poses.emplace_back(body.nodeId, body.worldTransform);
    _scene.setBodyWorldPoses(std::move(poses));
  }

  // In metres in the file's frame.
  PhVector3f at(const std::string &name) const {
    const PhNode3d *node = find(*_scene.rootNode(), name);
    if (!node) {
      ADD_FAILURE() << "no node " << name;
      return PhVector3f::Zero();
    }
    const Eigen::Vector4f place = node->worldMatrix().toEigen().col(3);
    return inFile(_frame, PhVector3f(place.x(), place.y(), place.z()));
  }

private:
  const Frame &_frame;
  PhUsdTestFiles _files;
  PhSceneContainer3dResource _model;
  PhScene3d _scene;
  PH_USD_PROVIDER _provider;
  std::unique_ptr<PhPhysicsWorld> _world;
};

void expectNear(const PhVector3f &a, const PhVector3f &b, float within) {
  EXPECT_NEAR(a.x(), b.x(), within);
  EXPECT_NEAR(a.y(), b.y(), within);
  EXPECT_NEAR(a.z(), b.z(), within);
}

// `v` turned right-handed about `axis`, both along axes of the file.
PhVector3f turned(const PhVector3f &v, const PhVector3f &axis, float degrees) {
  const float angle = degrees * std::numbers::pi_v<float> / 180.0f;
  const Eigen::Vector3f a(axis.x(), axis.y(), axis.z());
  const Eigen::Vector3f to =
      Eigen::AngleAxisf(angle, a) * Eigen::Vector3f(v.x(), v.y(), v.z());
  return PhVector3f(to.x(), to.y(), to.z());
}

} // namespace

// The ball, the box that is its own body, scaled, and the crate that is a mesh
// come to lie on the ground. The ghost passes it.
TEST(PhUsdSimulation, WhatFallsLandsOnTheGround) {
  const Frame &frame = kCentimetresZUp;
  const std::string body = "\" (\n    prepend apiSchemas = "
                           "[\"PhysicsRigidBodyAPI\", \"PhysicsCollisionAPI\"";
  const auto placed = [](const char *at, const char *scale) {
    return "    double3 xformOp:translate = " + std::string(at) +
           "\n    float3 xformOp:scale = " + scale +
           "\n    uniform token[] xformOpOrder = [\"xformOp:translate\", "
           "\"xformOp:scale\"]\n";
  };
  Played played(
      frame,
      gravity(frame, 5.0f) +
          "def Cube \"Ground\" (\n    prepend apiSchemas = "
          "[\"PhysicsCollisionAPI\"]\n)\n{\n    double size = 2\n" +
          placed("(0, 0, -50)", "(1000, 1000, 50)") + "}\n" +
          "def Sphere \"Ball" + body + "]\n)\n{\n    double radius = 1\n" +
          placed("(-200, 0, 200)", "(10, 10, 10)") + "}\n" + "def Cube \"Box" +
          body + "]\n)\n{\n    double size = 2\n" +
          placed("(0, 0, 100)", "(30, 20, 10)") + "}\n" + "def Mesh \"Crate" +
          body +
          ", \"PhysicsMeshCollisionAPI\"]\n)\n{\n"
          "    uniform token physics:approximation = \"convexHull\"\n"
          "    int[] faceVertexCounts = [4, 4, 4, 4, 4, 4]\n"
          "    int[] faceVertexIndices = [0, 3, 2, 1, 4, 5, 6, 7, 0, 1, 5, 4, "
          "1, 2, 6, 5, 2, 3, 7, 6, 3, 0, 4, 7]\n"
          "    point3f[] points = [(-1, -1, -1), (1, -1, -1), (1, 1, -1), "
          "(-1, 1, -1), (-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)]\n" +
          placed("(200, 0, 100)", "(30, 30, 15)") + "}\n" +
          "def Sphere \"Ghost" + body +
          ", \"PhysicsFilteredPairsAPI\"]\n)\n{\n"
          "    double radius = 10\n"
          "    rel physics:filteredPairs = </Ground>\n" +
          placed("(0, 300, 100)", "(1, 1, 1)") + "}\n");
  ASSERT_TRUE(played);

  // Half of 5 m/s², as far as the steps have it.
  played.play(0.4);
  expectNear(played.at("Ball"), {-2.0f, 0.0f, 1.6f}, 0.02f);

  played.play(2.6);
  expectNear(played.at("Ball"), {-2.0f, 0.0f, 0.1f}, 0.02f);
  expectNear(played.at("Box"), {0.0f, 0.0f, 0.1f}, 0.02f);
  expectNear(played.at("Crate"), {2.0f, 0.0f, 0.15f}, 0.02f);
  EXPECT_LT(played.at("Ghost").z(), -5.0f);
}

// Falls about its hinge as far as that lets it: -30 degrees one way and 60 the
// other, so that a turn the wrong way about ends elsewhere.
TEST(PhUsdSimulation, AHingeStopsWhereItsLimitIs) {
  struct Case {
    const char *name;
    const Frame &frame;
    PhVector3f along;
    const char *axis;
    PhVector3f about;
    bool armFirst;  // the joint's first body, not its second
    float standing; // how far it is turned in the file
    float rest;     // how far it is turned in the end
  };
  const PhVector3f x(1, 0, 0), y(0, 1, 0), z(0, 0, 1);
  const Case cases[] = {
      {"about Z", kMetresYUp, x, "Z", z, false, 0.0f, -30.0f},
      {"about Z, the other way out", kMetresYUp, -x, "Z", z, false, 0.0f,
       60.0f},
      {"about X", kMetresYUp, z, "X", x, false, 0.0f, 60.0f},
      {"about X, the other way out", kMetresYUp, -z, "X", x, false, 0.0f,
       -30.0f},
      {"about Z, the bodies swapped", kMetresYUp, x, "Z", z, true, 0.0f,
       -60.0f},
      {"about Z, turned already", kMetresYUp, x, "Z", z, false, 20.0f, -30.0f},
      {"about Y, Z up", kCentimetresZUp, x, "Y", y, false, 0.0f, 60.0f},
      {"about X, Z up", kCentimetresZUp, y, "X", x, false, 0.0f, -30.0f},
      {"about X, Z up, the bodies swapped", kCentimetresZUp, y, "X", x, true,
       0.0f, -60.0f},
  };
  for (const Case &each : cases) {
    SCOPED_TRACE(std::string(each.frame.name) + ", " + each.name);
    const PhVector3f pivot = each.frame.zUp ? PhVector3f(0.2f, 0.3f, 1.0f)
                                            : PhVector3f(0.2f, 1.0f, 0.3f);
    const std::string at = text(pivot * each.frame.unit);
    const std::string world = each.armFirst ? "1" : "0";
    Played played(
        each.frame,
        gravity(each.frame, 9.81f) +
            arm(each.frame, each.along,
                "    double3 xformOp:translate = " + at +
                    "\n    float xformOp:rotate" + each.axis + " = " +
                    std::to_string(each.standing) +
                    "\n    uniform token[] xformOpOrder = "
                    "[\"xformOp:translate\", \"xformOp:rotate" +
                    each.axis + "\"]\n") +
            "def PhysicsRevoluteJoint \"Hinge\"\n{\n    rel physics:body" +
            (each.armFirst ? "0" : "1") +
            " = </Arm>\n    point3f physics:localPos" + world + " = " + at +
            "\n    uniform token physics:axis = \"" + each.axis +
            "\"\n    float physics:lowerLimit = -30\n"
            "    float physics:upperLimit = 60\n}\n");
    if (!played) {
      ADD_FAILURE() << "not played";
      continue;
    }
    expectNear(played.at("Tip"),
               pivot + turned(each.along, each.about, each.standing) * 0.5f,
               1e-3f);
    played.play(4.0);
    // Three degrees of give at the end of the bar.
    expectNear(played.at("Tip"),
               pivot + turned(each.along, each.about, each.rest) * 0.5f,
               0.027f);
  }
}

// How fast it falls is by how its mass lies about the hinge, which the file
// leaves to its colliders.
TEST(PhUsdSimulation, AHingeSwingsByWhereItsMassIs) {
  for (const Frame *frame : {&kMetresYUp, &kCentimetresZUp}) {
    SCOPED_TRACE(frame->name);
    Played played(*frame, gravity(*frame, 9.81f) + arm(*frame, {1, 0, 0}, "") +
                              "def PhysicsRevoluteJoint \"Hinge\"\n{\n"
                              "    rel physics:body1 = </Arm>\n"
                              "    uniform token physics:axis = \"" +
                              (frame->zUp ? "Y" : "Z") + "\"\n}\n");
    if (!played) {
      ADD_FAILURE() << "not played";
      continue;
    }
    played.play(0.25);
    // Half a metre by a tenth, about its middle and that about the end.
    const double inertia = (0.25 + 0.01) / 12.0 + 0.25 * 0.25;
    double angle = 0.0, speed = 0.0;
    for (int i = 0; i < 25000; ++i) {
      speed += 9.81 * 0.25 * std::cos(angle) / inertia * 1e-5;
      angle += speed * 1e-5;
    }
    const float fallen = static_cast<float>(-0.5 * std::sin(angle));
    const PhVector3f tip = played.at("Tip");
    EXPECT_NEAR(frame->zUp ? tip.z() : tip.y(), fallen, 0.02f);
  }
}

// A servo of the file turns it to where that says, by its stiffness for each
// degree.
TEST(PhUsdSimulation, ADriveTurnsAHingeToItsTarget) {
  for (const Frame *frame : {&kMetresYUp, &kCentimetresZUp}) {
    SCOPED_TRACE(frame->name);
    // Of a torque in the file's units: mass times length twice.
    const float torque = frame->unit * frame->unit;
    Played played(
        *frame,
        gravity(*frame, 0.0f) + arm(*frame, {1, 0, 0}, "") +
            "def PhysicsRevoluteJoint \"Hinge\" (\n    prepend apiSchemas = "
            "[\"PhysicsDriveAPI:angular\"]\n)\n{\n"
            "    rel physics:body1 = </Arm>\n"
            "    uniform token physics:axis = \"" +
            (frame->zUp ? "Z" : "Y") +
            "\"\n    float drive:angular:physics:targetPosition = 40\n"
            "    float drive:angular:physics:stiffness = " +
            std::to_string(5.0f * torque) +
            "\n    float drive:angular:physics:damping = " +
            std::to_string(0.4f * torque) + "\n}\n");
    if (!played) {
      ADD_FAILURE() << "not played";
      continue;
    }
    played.play(3.0);
    expectNear(played.at("Tip"),
               turned({1, 0, 0},
                      frame->zUp ? PhVector3f(0, 0, 1) : PhVector3f(0, 1, 0),
                      40.0f) *
                   0.5f,
               0.02f);
  }
}

// Along the axis of the file that the engine has the other way.
TEST(PhUsdSimulation, ADriveMovesASliderToItsEnd) {
  Played played(kMetresYUp, gravity(kMetresYUp, 0.0f) +
                                arm(kMetresYUp, {1, 0, 0}, "") +
                                R"(def PhysicsPrismaticJoint "Rail" (
    prepend apiSchemas = ["PhysicsDriveAPI:linear"]
)
{
    rel physics:body1 = </Arm>
    uniform token physics:axis = "Z"
    float physics:lowerLimit = -0.2
    float physics:upperLimit = 0.6
    float drive:linear:physics:targetVelocity = 0.25
    float drive:linear:physics:damping = 1000
}
)");
  ASSERT_TRUE(played);
  played.play(1.0);
  expectNear(played.at("Arm"), {0.0f, 0.0f, 0.25f}, 0.03f);
  played.play(3.0);
  expectNear(played.at("Arm"), {0.0f, 0.0f, 0.6f}, 0.03f);
}
