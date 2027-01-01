#pragma once

#include <core/PhByteArray.hpp>
#include <core/PhColor.hpp>
#include <core/PhTextureSampling.hpp>
#include <core/PhUvPlacement.hpp>
#include <math/PhMatrix.hpp>
#include <math/PhQuaternion.hpp>
#include <math/PhVector.hpp>
#include <physics/PhPhysicsTypes.hpp>
#include <reflection/PhApi.hpp>
#include <reflection/PhVariant.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <Eigen/Dense>

class PhImage;

// Codec specific, except for what a caller may know about a file that the file
// itself does not say. A format that states its axes and unit (glTF, FBX,
// Collada) is believed instead; one that does not (OBJ, STL) is read as told:
//   upAxis     "y" or "z", the file's up (right handed either way)
//   unitScale  metres per file unit
// A URDF's meshes, say, are metres with z up, whatever their format.
//
// And which of the variants the file offers to take, where not those it says:
//   variants   a map of names, each Ph3dDecodeVariantSet::key's
//
// And for whoever may not need the pixels of all pictures, as they are most of
// what a model takes to read:
//   encodedPictures  true: a picture may come as its file has it
//                    (Ph3dDecodeTexture::encoded)
using Ph3dDecodeParams = std::unordered_map<std::string, PhVariant>;

struct Ph3dDecodeVertex {
  PhVector3f position;
  PhVector3f normal;
  PhColor color;
  PhVector2f texCoord;
};

// How the indices group into primitives. Mirrors PhMesh3d::Topology.
enum class Ph3dDecodeTopology : uint8_t { Triangles, Lines };

struct Ph3dDecodeMesh {
  std::string name;
  Ph3dDecodeTopology topology = Ph3dDecodeTopology::Triangles;
  std::vector<Ph3dDecodeVertex> vertices;
  // PhMesh3d::secondTexCoords.
  std::vector<PhVector2f> secondTexCoords;
  std::vector<uint32_t> indices;
  // A skinned mesh's influences, one entry per vertex (empty when it is not
  // skinned): four joints, indices into its skin's joints, and their weights.
  std::vector<std::array<uint16_t, 4>> joints;
  std::vector<PhVector4f> weights;
  // Morph targets (blend shapes): each moves every vertex by an offset --
  // position, and normal when it says -- as far as its weight, which is
  // `weight` until told otherwise.
  struct MorphTarget {
    std::string name;
    std::vector<PhVector3f> positions;
    std::vector<PhVector3f> normals; // empty: the normals stay
    float weight = 0.0f;
  };
  std::vector<MorphTarget> morphTargets;
};

struct Ph3dDecodeTexture {
  std::string name;
  // The pixels, in place of those here when it is not null: a picture made for
  // the GPU has other formats (PhCookedModel.hpp).
  std::shared_ptr<PhImage> picture;
  // The picture's file (a JPEG), in place of the pixels when it is not empty:
  // only where that was asked for. phDecodeModelPicture reads them from it.
  PhByteArray encoded;
  PhByteArray data;
  int width = 0;
  int height = 0;
  int channels = 0;
  // How the file asks for it to be sampled (a glTF sampler, an FBX texture's
  // wrap). Repeat and linear are what both formats mean when they say nothing.
  PhTextureWrap wrapU = PhTextureWrap::Repeat;
  PhTextureWrap wrapV = PhTextureWrap::Repeat;
  PhTextureFilter minFilter = PhTextureFilter::Linear;
  PhTextureFilter magFilter = PhTextureFilter::Linear;
  // The texture's index in the file, for a format layered on it that names
  // textures so; -1 when the format has none.
  int source = -1;
  // What the file knows it by, see Ph3dDecodeResult.
  std::string key;
};

// A material as the file describes it, in the vocabulary the engine shades
// with. The names are OpenPBR's, which both sources already speak: glTF's
// metallic-roughness maps onto it directly, and ufbx normalises every FBX
// material flavour -- Phong, Lambert, Standard Surface, Principled -- onto very
// nearly this same set before we ever see it.
//
// The defaults are PhPbrMaterial3dResource's, so a source that says nothing
// about a parameter leaves it exactly where the engine would have.
struct Ph3dDecodeMaterial {
  std::string name;

  PhColor baseColor = {1.0f, 1.0f, 1.0f, 1.0f};
  float baseMetalness = 0.0f;
  float baseDiffuseRoughness = 0.0f;

  float specularRoughness = 0.5f;
  float specularWeight = 1.0f;
  float specularIor = 1.5f;
  PhColor specularColor = {1.0f, 1.0f, 1.0f, 1.0f};
  float specularRoughnessAnisotropy = 0.0f;
  float geometryTangentRotation = 0.0f; // degrees

  float coatWeight = 0.0f;
  float coatRoughness = 0.1f;
  float coatIor = 1.5f;
  float coatDarkening = 0.0f;
  PhColor coatColor = {1.0f, 1.0f, 1.0f, 1.0f};
  float coatRoughnessAnisotropy = 0.0f;
  float geometryCoatTangentRotation = 0.0f; // degrees

  float thinFilmWeight = 0.0f;
  float thinFilmThickness = 0.5f; // micrometres
  float thinFilmIor = 1.4f;

  float fuzzWeight = 0.0f;
  PhColor fuzzColor = {1.0f, 1.0f, 1.0f, 1.0f};
  float fuzzRoughness = 0.5f;

  float transmissionWeight = 0.0f;
  PhColor transmissionColor = {1.0f, 1.0f, 1.0f, 1.0f};
  float transmissionDepth = 0.0f;
  float transmissionDispersionScale = 0.0f;
  float transmissionDispersionAbbeNumber = 20.0f;
  float geometryThickness = 0.1f;
  bool geometryThinWalled = false;

  float subsurfaceWeight = 0.0f;
  PhColor subsurfaceColor = {0.8f, 0.8f, 0.8f, 1.0f};
  float subsurfaceRadius = 0.01f; // metres
  PhColor subsurfaceRadiusScale = {1.0f, 0.5f, 0.25f, 1.0f};
  float subsurfaceScatterAnisotropy = 0.0f;
  float subsurfaceTranslucency = 0.0f;

  PhColor emissionColor = {0.0f, 0.0f, 0.0f, 1.0f};
  float emissionLuminance = 0.0f;

  float geometryOcclusion = 1.0f;

  bool doubleSided = false;
  bool transparent = false;
  // Shown in its base colour whatever light there is, and in nothing else.
  bool unlit = false;
  // Below this opacity nothing is drawn (a cutout); 0 cuts nothing.
  float alphaCutoff = 0.0f;

  // Indices into Ph3dDecodeResult::textures, or -1 for "no map". Indices rather
  // than the pixels themselves so a texture used by several materials is
  // decoded and stored once.
  //
  // Which slot a texture lands in decides how it is read: the base colour,
  // emission and fuzz colour maps are display-encoded, the rest carry linear
  // data (roughness is not a colour), and confusing the two is invisible until
  // the shading is subtly wrong everywhere.
  int baseColorMap = -1;
  int metalnessRoughnessMap = -1;
  int normalMap = -1;
  int geometryOcclusionMap = -1;
  int emissionColorMap = -1;
  int specularRoughnessAnisotropyMap = -1;
  int fuzzColorMap = -1;
  int fuzzRoughnessMap = -1;
  int coatWeightMap = -1;
  int coatRoughnessMap = -1;
  int coatNormalMap = -1;

  // How the maps lie on the surface, and those that lie another way.
  PhUvPlacement placement;
  std::vector<PhMapPlacement> mapPlacements;

  // What the file knows it by, see Ph3dDecodeResult.
  std::string key;

  // `maps` are all it has. The way most of them lie is the material's, the
  // first such one's where several are as many, and only the others have their
  // own.
  void place(const std::vector<PhMapPlacement> &maps) {
    std::ptrdiff_t most = 0;
    for (const PhMapPlacement &map : maps) {
      const auto alike =
          std::ranges::count(maps, map.placement, &PhMapPlacement::placement);
      if (alike > most) {
        most = alike;
        placement = map.placement;
      }
    }
    for (const PhMapPlacement &map : maps)
      if (map.placement != placement)
        mapPlacements.push_back(map);
  }

  // For a format that states the roughness along the tangent and across it,
  // each squared, rather than a roughness and an anisotropy. `along` is the
  // greater.
  void setRoughnessEachWay(float along, float across) {
    if (along <= 0.0f)
      return;
    specularRoughnessAnisotropy = 1.0f - across / along;
    specularRoughness =
        std::pow((along * along + across * across) / 2.0f, 0.25f);
  }
};

struct Ph3dDecodePrimitive {
  Ph3dDecodeMesh mesh;
  // Index into Ph3dDecodeResult::materials, or -1 when the source gave the
  // primitive none.
  int material = -1;
  // What the file knows it by, see Ph3dDecodeResult.
  std::string key;
  // Of one whose points move by themselves, or that is another mesh as time
  // goes: the seconds there is one for, rising, where the first animation
  // begins at 0. Those are read one by one (Ph3dCodecInterface::decodeMoment),
  // which takes a key; `mesh` is as at the first.
  std::vector<double> moves;
};

// One that moves as it is at one of its times.
struct Ph3dDecodeMoment {
  // Where the vertices of its `mesh` are then, and the way they face: as many
  // as it has, in the same order.
  std::vector<PhVector3f> positions, normals;
  // Or another mesh altogether, where there are none of those.
  Ph3dDecodeMesh mesh;
};

// One node of the file's hierarchy, where it is relative to its parent.
struct Ph3dDecodeNode {
  std::string name;
  int parent = -1; // index in Ph3dDecodeResult::nodes; -1 for a root
  PhVector3f position = PhVector3f::Zero();
  PhQuaternionf rotation = PhQuaternionf::Identity();
  PhVector3f scale = PhVector3f::Ones();
  // Primitives drawn here, in the node's space. One primitive may be drawn by
  // several nodes.
  std::vector<int> primitives;
  int skin = -1;   // index in Ph3dDecodeResult::skins
  int camera = -1; // index in Ph3dDecodeResult::cameras
  int light = -1;  // index in Ph3dDecodeResult::lights
  // Its primitives are drawn many times over, where these say; index in
  // Ph3dDecodeResult::copies. No skin bends them.
  int copies = -1;
  // The node's index in the file, for a format layered on it that names nodes
  // so (a VRM's bones are glTF node indices). The result's own order differs:
  // a parent always comes first. -1 when the format has no such index.
  int source = -1;
};

// What deforms a skinned mesh: the nodes that are its joints, and where each
// was when the mesh was bound to it (the inverse of its model-space matrix).
struct Ph3dDecodeSkin {
  std::string name;
  std::vector<int> joints; // node indices
  std::vector<PhMatrix4f> inverseBindMatrices;
  // What the file knows it by, see Ph3dDecodeResult.
  std::string key;
};

// A camera, at its node and looking along the node's forward axis: +Z in the
// engine's frame, -Z in a right-handed one (ph3dMirrorDepth makes one of the
// other).
struct Ph3dDecodeCamera {
  std::string name;
  float fieldOfView = 60.0f; // from top to bottom, degrees
  float aspectRatio = 16.0f / 9.0f;
  float nearPlane = 0.1f;
  float farPlane = 1000.0f;
  // As PhCameraComponent3d::lensShift, in half frames.
  PhVector2f lensShift = PhVector2f(0.0f, 0.0f);
  // What the file knows it by, see Ph3dDecodeResult.
  std::string key;
};

// A light at its node, shining along the forward axis a camera looks along.
struct Ph3dDecodeLight {
  enum class Kind : uint8_t { Directional, Point, Spot, Rectangle, Disk };
  std::string name;
  Kind kind = Kind::Point;
  PhColor color = {1.0f, 1.0f, 1.0f, 1.0f};
  // What falls on a surface facing it, of which a white, matt one sends back a
  // pi'th each way: as it is of a directional one, else over the distance in
  // metres squared. Of a rectangle and a disk, from where they look small.
  float intensity = 1.0f;
  // The file has it in lux and candela, for a camera to expose. Else it is as
  // bright in every camera, and 1/(d^2 + 1) of it is left at d metres.
  bool isInUnits = false;
  float range = 10.0f; // metres
  // From the axis to where the cone ends, and to where it begins to fade;
  // degrees.
  float spotAngle = 45.0f;
  float innerSpotAngle = 30.0f;
  // Of a rectangle or disk, along the node's X and Y axes and before its scale;
  // metres.
  PhVector2f size = PhVector2f(1.0f, 1.0f);
  bool castShadows = false;
  // What the file knows it by, see Ph3dDecodeResult.
  std::string key;
};

// Where the copies of what a node draws stand in the node's space, each with
// an entry in every list that is not empty.
struct Ph3dDecodeCopies {
  std::string name;
  std::vector<PhVector3f> positions;
  std::vector<PhQuaternionf> rotations;
  std::vector<PhVector3f> scales; // none below 0
  // What multiplies the material's, as seen on screen.
  std::vector<PhColor> colors;
  // What the file knows it by, see Ph3dDecodeResult.
  std::string key;
};

// Versions of a part the file offers, one at a time.
struct Ph3dDecodeVariantSet {
  // What Ph3dDecodeParams' "variants" call it; its own among the file's.
  std::string key;
  std::string name;
  std::string owner; // what it is of, for people
  std::vector<std::string> options;
  std::string selected; // the one read; empty for none
  std::string authored; // the one the file says
};

// One animated property of one node.
struct Ph3dDecodeChannel {
  // Weights: the morph targets' weights of the mesh the node draws.
  // FieldOfView: of its camera, as Ph3dDecodeCamera has it.
  enum class Property : uint8_t {
    Position,
    Rotation,
    Scale,
    Weights,
    FieldOfView
  };
  enum class Interpolation : uint8_t { Step, Linear, CubicSpline };
  int node = -1;
  Property property = Property::Position;
  // Weights: the one morph target the channel moves, by its index in the
  // mesh's; -1, every target, one value each per key.
  int target = -1;
  Interpolation interpolation = Interpolation::Linear;
  std::vector<float> times; // seconds
  // Per key, 3 values (position, scale), 4 (rotation, x y z w), 1 (field of
  // view) or one per morph target it moves (weights, in the targets' order);
  // for a cubic spline, an in-tangent, the value and an out-tangent, in that
  // order, each already per second.
  std::vector<float> values;
};

struct Ph3dDecodeAnimation {
  std::string name;
  std::vector<Ph3dDecodeChannel> channels;
};

// What the file says of how its nodes move and meet. Everything is in the frame
// of the node it is on, whose scale it leaves out: a body's is its place and
// its turn, and no more.
struct Ph3dDecodePhysics {
  // A rigid body: a node, and what is under it as far as the next.
  struct Body {
    int node = -1;
    PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Dynamic;
    float mass = 1.0f; // kg
    PhVector3f centerOfMass = PhVector3f::Zero();
    // Zero: as its colliders have it.
    PhVector3f inertiaDiagonal = PhVector3f::Zero();
    PhQuaternionf inertiaRotation = PhQuaternionf::Identity();
    // In the model's frame, per second, the turn in radians.
    PhVector3f linearVelocity = PhVector3f::Zero();
    PhVector3f angularVelocity = PhVector3f::Zero();
    bool startAsleep = false;
    std::vector<int> passes; // the bodies it goes through
  };
  // As PhCollisionShapeResource has them.
  struct Shape {
    std::string name;
    PhCollisionShapeType type = PhCollisionShapeType::Box;
    PhVector3f halfExtents = PhVector3f(0.5f, 0.5f, 0.5f);
    float radius = 0.5f;
    float height = 1.0f;
    int primitive = -1; // of a hull or a mesh; no node need draw it
    std::string key;
  };
  struct Surface {
    std::string name;
    float friction = 0.6f;
    float restitution = 0.0f;
    float density = 1.0f;
    std::string key;
  };
  // Its shape is as large as it says, whatever the scale of its node.
  struct Collider {
    int node = -1;
    int shape = -1;
    int surface = -1; // -1: any
    PhVector3f position = PhVector3f::Zero();
    PhQuaternionf rotation = PhQuaternionf::Identity();
    uint32_t layer = 1;
    uint32_t mask = 0xffffffffu;
  };
  // What moves a joint: with a stiffness toward a place, without one at a
  // speed.
  struct Drive {
    // Radians or metres from where the file has the joint, or those per second
    // of a speed.
    float target = 0.0f;
    float stiffness = 0.0f;
    float damping = 0.0f;
    float maxForce = 0.0f; // 0: any
  };
  struct Joint {
    std::string name;
    int body = -1; // what it holds, in whose frame it is; index in bodies
    int to = -1;   // what to; index in bodies
    PhPhysicsJointType type = PhPhysicsJointType::Fixed;
    PhVector3f anchor = PhVector3f::Zero();
    PhVector3f axis = PhVector3f(0.0f, 1.0f, 0.0f);
    // Radians or metres from where the file has it; the same for none.
    float lowerLimit = 0.0f;
    float upperLimit = 0.0f;
    // More than it can take, in N and N m; 0: it never gives way.
    float breakForce = 0.0f;
    float breakTorque = 0.0f;
    std::optional<Drive> drive;
  };

  std::vector<Body> bodies;
  std::vector<Shape> shapes;
  std::vector<Surface> surfaces;
  std::vector<Collider> colliders;
  std::vector<Joint> joints;
  // Of a file that is a world of its own; metres per second squared.
  std::optional<PhVector3f> gravity;

  bool empty() const { return bodies.empty() && !gravity; }
};

struct Ph3dDecodeResult {
  // Shared tables. A file's materials and textures belong to the file, not to
  // whichever primitive happened to mention them first -- keeping them here is
  // what stops one texture becoming N copies of itself.
  //
  // What a user changed on one, or hung on it, is found again by its place in
  // the table -- or by its key, from a format that names its parts for good (a
  // USD prim's path): then it is found also after the file gained a part before
  // it. A key is its own among its table's, and holds no '#' or ':'.
  std::vector<Ph3dDecodeTexture> textures;
  std::vector<Ph3dDecodeMaterial> materials;
  std::vector<Ph3dDecodePrimitive> primitives;
  // The file's hierarchy. Empty when a codec has none to give: its primitives
  // are then already in model space. With nodes, a primitive is in the space
  // of each node that draws it.
  std::vector<Ph3dDecodeNode> nodes;
  std::vector<Ph3dDecodeSkin> skins;
  std::vector<Ph3dDecodeAnimation> animations;
  // Placed by the nodes that name them.
  std::vector<Ph3dDecodeCamera> cameras;
  std::vector<Ph3dDecodeLight> lights;
  std::vector<Ph3dDecodeCopies> copies;
  Ph3dDecodePhysics physics;
  // What else the file could have been read as.
  std::vector<Ph3dDecodeVariantSet> variantSets;
};

// What each part of a table is called in the id it is published under: its key,
// or its index when it has none (or another part has it already).
template <typename Part>
std::vector<std::string> ph3dPartNames(const std::vector<Part> &parts) {
  std::vector<std::string> names(parts.size());
  std::unordered_set<std::string> taken;
  for (size_t i = 0; i < parts.size(); ++i) {
    const std::string &key = parts[i].key;
    names[i] =
        !key.empty() && taken.insert(key).second ? key : std::to_string(i);
  }
  return names;
}

// Turns a mesh's triangles over. A mirroring transform reverses the winding,
// so whatever applies one rewinds to keep the triangles facing out.
inline void ph3dRewind(Ph3dDecodeMesh &mesh) {
  if (mesh.topology != Ph3dDecodeTopology::Triangles)
    return;
  // Without indices the vertices themselves are the triangle list.
  if (mesh.indices.empty())
    for (size_t i = 0; i + 2 < mesh.vertices.size(); i += 3) {
      std::swap(mesh.vertices[i + 1], mesh.vertices[i + 2]);
      if (i + 2 < mesh.joints.size()) {
        std::swap(mesh.joints[i + 1], mesh.joints[i + 2]);
        std::swap(mesh.weights[i + 1], mesh.weights[i + 2]);
      }
      for (auto &target : mesh.morphTargets) {
        if (i + 2 < target.positions.size())
          std::swap(target.positions[i + 1], target.positions[i + 2]);
        if (i + 2 < target.normals.size())
          std::swap(target.normals[i + 1], target.normals[i + 2]);
      }
    }
  else
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
      std::swap(mesh.indices[i + 1], mesh.indices[i + 2]);
}

// Brings a right-handed, Y-up result into the engine's left-handed frame (Y up,
// Z forward, X right) by mirroring it through its depth axis and rewinding its
// triangles. A file that is Z-up turns its up onto Y first and then calls this.
//
// Mirroring through depth rather than X is what keeps the named views
// together: the engine's Front, Top and Right show what the authoring tool's
// views of the same name showed, and a model that faced its front view faces
// the engine's.
//
// Everything placed in space goes through the same mirror S = diag(1, 1, -1):
// a point or a translation is S p, a rotation S R S (a quaternion keeps w and
// z and negates x and y), a matrix S M S. Scale is unchanged.
inline void ph3dMirrorDepth(Ph3dDecodeResult &result) {
  for (auto &primitive : result.primitives) {
    Ph3dDecodeMesh &mesh = primitive.mesh;
    for (auto &vertex : mesh.vertices) {
      vertex.position.z() = -vertex.position.z();
      vertex.normal.z() = -vertex.normal.z();
    }
    for (auto &target : mesh.morphTargets) {
      for (auto &offset : target.positions)
        offset.z() = -offset.z();
      for (auto &offset : target.normals)
        offset.z() = -offset.z();
    }
    ph3dRewind(mesh);
  }
  const auto mirrorRotation = [](float *xyzw) {
    xyzw[0] = -xyzw[0];
    xyzw[1] = -xyzw[1];
  };
  for (auto &node : result.nodes) {
    node.position.z() = -node.position.z();
    node.rotation = PhQuaternionf(node.rotation.w(), -node.rotation.x(),
                                  -node.rotation.y(), node.rotation.z());
  }
  for (auto &copies : result.copies) {
    for (auto &position : copies.positions)
      position.z() = -position.z();
    for (auto &rotation : copies.rotations)
      rotation = PhQuaternionf(rotation.w(), -rotation.x(), -rotation.y(),
                               rotation.z());
  }
  // What turns something goes the other way round where a place is mirrored.
  const auto place = [](PhVector3f &v) { v.z() = -v.z(); };
  const auto turn = [](PhVector3f &v) {
    v.x() = -v.x();
    v.y() = -v.y();
  };
  const auto turned = [](PhQuaternionf &q) {
    q = PhQuaternionf(q.w(), -q.x(), -q.y(), q.z());
  };
  for (auto &body : result.physics.bodies) {
    place(body.centerOfMass);
    turned(body.inertiaRotation);
    place(body.linearVelocity);
    turn(body.angularVelocity);
  }
  for (auto &collider : result.physics.colliders) {
    place(collider.position);
    turned(collider.rotation);
  }
  for (auto &joint : result.physics.joints) {
    place(joint.anchor);
    if (joint.type == PhPhysicsJointType::Slider)
      place(joint.axis);
    else
      turn(joint.axis);
  }
  if (result.physics.gravity)
    place(*result.physics.gravity);
  for (auto &skin : result.skins)
    for (auto &matrix : skin.inverseBindMatrices)
      for (int i = 0; i < 4; ++i) {
        matrix.toEigen()(2, i) = -matrix.toEigen()(2, i);
        matrix.toEigen()(i, 2) = -matrix.toEigen()(i, 2);
      }
  for (auto &animation : result.animations)
    for (auto &channel : animation.channels) {
      using Property = Ph3dDecodeChannel::Property;
      if (channel.property != Property::Position &&
          channel.property != Property::Rotation)
        continue;
      const size_t width = channel.property == Property::Rotation ? 4 : 3;
      for (size_t at = 0; at + width <= channel.values.size(); at += width) {
        if (channel.property == Property::Rotation)
          mirrorRotation(&channel.values[at]);
        else
          channel.values[at + 2] = -channel.values[at + 2];
      }
    }
}

// Where one of a node's copies stands, by the node.
inline Eigen::Matrix4f ph3dCopyMatrix(const Ph3dDecodeCopies &copies,
                                      size_t index) {
  Eigen::Matrix4f at = Eigen::Matrix4f::Identity();
  if (index < copies.rotations.size())
    at.topLeftCorner<3, 3>() =
        copies.rotations[index].toEigen().toRotationMatrix();
  if (index < copies.scales.size())
    at.topLeftCorner<3, 3>() *= copies.scales[index].toEigen().asDiagonal();
  at.topRightCorner<3, 1>() = copies.positions[index].toEigen();
  return at;
}

// Where each node stands in model space.
inline std::vector<Eigen::Matrix4f>
ph3dWorldMatrices(const std::vector<Ph3dDecodeNode> &nodes) {
  std::vector<Eigen::Matrix4f> world(nodes.size());
  for (size_t i = 0; i < nodes.size(); ++i) {
    const Ph3dDecodeNode &node = nodes[i];
    Eigen::Matrix4f local = Eigen::Matrix4f::Identity();
    local.topLeftCorner<3, 3>() = node.rotation.toEigen().toRotationMatrix() *
                                  node.scale.toEigen().asDiagonal();
    local.topRightCorner<3, 1>() = node.position.toEigen();
    // A parent always comes before its children.
    world[i] = node.parent >= 0 && static_cast<size_t>(node.parent) < i
                   ? Eigen::Matrix4f(world[node.parent] * local)
                   : local;
  }
  return world;
}

// The result as a pile of meshes in model space: each primitive moved to where
// every node that draws it puts it (a copy per node, or as many as the node
// has), and the hierarchy, skins, animations, cameras, lights and physics
// dropped. For a reader that wants geometry only -- a robot's link mesh -- and
// not a model to animate. A skinned mesh stays as it was bound.
inline void ph3dFlatten(Ph3dDecodeResult &result) {
  if (result.nodes.empty())
    return;
  const std::vector<Eigen::Matrix4f> world = ph3dWorldMatrices(result.nodes);
  std::vector<Ph3dDecodePrimitive> placed;
  const auto place = [&](int index, const Eigen::Matrix4f &at) {
    if (index < 0 || static_cast<size_t>(index) >= result.primitives.size())
      return;
    Ph3dDecodePrimitive primitive = result.primitives[index];
    const Eigen::Matrix3f linear = at.topLeftCorner<3, 3>();
    const Eigen::Matrix3f normals = linear.inverse().transpose();
    for (auto &vertex : primitive.mesh.vertices) {
      const Eigen::Vector4f p =
          at * Eigen::Vector4f(vertex.position.x(), vertex.position.y(),
                               vertex.position.z(), 1.0f);
      vertex.position = PhVector3f(p.x(), p.y(), p.z());
      Eigen::Vector3f n = normals * vertex.normal.toEigen();
      if (n.squaredNorm() > 1e-20f)
        n.normalize();
      vertex.normal = PhVector3f(n);
    }
    // Offsets move as directions: the linear part alone.
    for (auto &target : primitive.mesh.morphTargets) {
      for (auto &offset : target.positions)
        offset = PhVector3f(Eigen::Vector3f(linear * offset.toEigen()));
      for (auto &offset : target.normals)
        offset = PhVector3f(Eigen::Vector3f(normals * offset.toEigen()));
    }
    primitive.mesh.joints.clear();
    primitive.mesh.weights.clear();
    primitive.moves.clear();
    if (linear.determinant() < 0.0f)
      ph3dRewind(primitive.mesh);
    placed.push_back(std::move(primitive));
  };
  for (size_t i = 0; i < result.nodes.size(); ++i) {
    const Ph3dDecodeNode &node = result.nodes[i];
    if (node.copies < 0 ||
        static_cast<size_t>(node.copies) >= result.copies.size()) {
      for (int index : node.primitives)
        place(index, world[i]);
      continue;
    }
    const Ph3dDecodeCopies &copies = result.copies[node.copies];
    for (size_t c = 0; c < copies.positions.size(); ++c)
      for (int index : node.primitives)
        place(index, world[i] * ph3dCopyMatrix(copies, c));
  }
  result.primitives = std::move(placed);
  result.nodes.clear();
  result.skins.clear();
  result.animations.clear();
  result.cameras.clear();
  result.lights.clear();
  result.copies.clear();
  result.physics = {};
}

// Another file a model's file is read with: its buffers, pictures, materials.
struct Ph3dCompanionFile {
  std::string path; // where it is
  // Where it is looked for from the folder of the model, so where a copy of
  // both has it. Empty when that is out of the folder.
  std::string place;
};

class PH_API Ph3dCodecInterface {
public:
  virtual ~Ph3dCodecInterface() = default;

  virtual const char *name() const = 0;

  // Lowercase extensions without the dot ("gltf", "glb"). The single source of
  // truth for which files this codec opens: the scene container resource claims
  // exactly the union of these, so a plugin codec's format imports with no
  // engine change.
  virtual const std::vector<std::string> &extensions() const = 0;

  // Into the engine's frame (see ph3dMirrorDepth): a codec never hands back
  // a file's own handedness.
  virtual bool decode(const std::string &filepath, Ph3dDecodeResult &out,
                      const Ph3dDecodeParams &params = {}) const = 0;

  // A primitive that moves (Ph3dDecodePrimitive::moves), by its key, as it is
  // at the `index`th of its times; in the frame decode() has it, which was
  // given the same `params`. Any thread, several at once. False with the reason
  // in `error`.
  virtual bool decodeMoment(const std::string & /*filepath*/,
                            const Ph3dDecodeParams & /*params*/,
                            const std::string & /*key*/, size_t /*index*/,
                            Ph3dDecodeMoment & /*out*/,
                            std::string &error) const {
    error = "nothing in such a file moves";
    return false;
  }

  // The files `filepath` cannot do without that are there, each once.
  virtual std::vector<Ph3dCompanionFile>
  companionsOf(const std::string & /*filepath*/) const {
    return {};
  }

  // Whether decode() would now keep whoever waits for it waiting (a CAD file
  // takes a minute), and would not the next time: the codec keeps what it made
  // of the file. Who has a person waiting then decodes once in the background
  // first.
  virtual bool needsConversion(const std::string & /*filepath*/) const {
    return false;
  }
};
