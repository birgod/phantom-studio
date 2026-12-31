#include "scene/3d/components/physics/PhDeformableComponent3d.hpp"

#include "core/PhByteArray.hpp"
#include "core/PhHash.hpp"
#include "core/PhMesh3d.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "scene/3d/PhMeshBends3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>

namespace {

std::vector<uint32_t> surfaceTextureCoordinateIndices(
    const PhPhysicsDeformableDesc &deformable,
    const std::vector<uint32_t> &elementCoordinates) {
  if (elementCoordinates.size() != deformable.elements.size())
    return {};
  if (deformable.dimension == 2)
    return elementCoordinates;
  if (deformable.dimension != 3 || deformable.elements.size() % 4 != 0)
    return {};

  struct Face {
    std::array<uint32_t, 3> coordinates{};
    int count = 0;
  };
  std::map<std::array<uint32_t, 3>, Face> faces;
  const auto addFace = [&](uint32_t a, uint32_t b, uint32_t c,
                           uint32_t opposite, uint32_t ta, uint32_t tb,
                           uint32_t tc) {
    if (a >= deformable.vertices.size() || b >= deformable.vertices.size() ||
        c >= deformable.vertices.size() ||
        opposite >= deformable.vertices.size())
      return;
    const auto &pa = deformable.vertices[a];
    if ((deformable.vertices[b] - pa)
            .cross(deformable.vertices[c] - pa)
            .dot(deformable.vertices[opposite] - pa) > 0.0f) {
      std::swap(b, c);
      std::swap(tb, tc);
    }
    std::array<uint32_t, 3> key{a, b, c};
    std::sort(key.begin(), key.end());
    auto &face = faces[key];
    if (face.count == 0)
      face.coordinates = {ta, tb, tc};
    ++face.count;
  };

  for (size_t i = 0; i < deformable.elements.size(); i += 4) {
    const uint32_t a = deformable.elements[i];
    const uint32_t b = deformable.elements[i + 1];
    const uint32_t c = deformable.elements[i + 2];
    const uint32_t d = deformable.elements[i + 3];
    const uint32_t ta = elementCoordinates[i];
    const uint32_t tb = elementCoordinates[i + 1];
    const uint32_t tc = elementCoordinates[i + 2];
    const uint32_t td = elementCoordinates[i + 3];
    addFace(a, c, b, d, ta, tc, tb);
    addFace(a, b, d, c, ta, tb, td);
    addFace(a, d, c, b, ta, td, tc);
    addFace(b, c, d, a, tb, tc, td);
  }

  std::vector<uint32_t> result;
  for (const auto &[_, face] : faces) {
    if (face.count != 1)
      continue;
    result.insert(result.end(), face.coordinates.begin(),
                  face.coordinates.end());
  }
  return result;
}

// What of the drawn mesh stays the same wherever the vertices go.
class Shape {
public:
  Shape(const PhPhysicsDeformableDesc &desc,
        const std::vector<PhVector2f> &coordinates,
        const std::vector<uint32_t> &elementCoordinates)
      : _isRope(desc.dimension == 1) {
    std::vector<uint32_t> indices;
    if (_isRope)
      buildRope(desc, indices);
    else
      buildSurface(desc, coordinates, elementCoordinates, indices);
    _indexCount = static_cast<uint32_t>(indices.size());
    _indices = PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                           indices.size() * sizeof(uint32_t));
  }

  // Null when there is nothing to draw.
  std::shared_ptr<PhMesh3d> meshAt(const std::vector<PhVector3f> &points,
                                   float radius) const {
    if (_indexCount == 0)
      return nullptr;
    const size_t count =
        _isRope ? _segments.size() * kSides * 2 : _corners.size() * 2;
    PhByteArray data(count * sizeof(PhMesh3d::Vertex));
    const std::span vertices(reinterpret_cast<PhMesh3d::Vertex *>(data.data()),
                             count);
    if (_isRope)
      putRope(points, std::max(0.0001f, radius), vertices);
    else
      putSurface(points, radius, vertices);
    auto mesh = std::make_shared<PhMesh3d>();
    mesh->setVertexData(std::move(data), static_cast<uint32_t>(count));
    mesh->setIndexData(_indices, _indexCount);
    PhMesh3d::PhSubMesh3d subMesh;
    subMesh.indexCount = _indexCount;
    mesh->addSubMesh(subMesh);
    return mesh;
  }

private:
  static constexpr uint32_t kSides = 8; // of a rope

  // Each segment a tube of its own: a ring around either end.
  void buildRope(const PhPhysicsDeformableDesc &desc,
                 std::vector<uint32_t> &indices) {
    for (size_t i = 0; i + 1 < desc.elements.size(); i += 2) {
      const uint32_t a = desc.elements[i], b = desc.elements[i + 1];
      if (a >= desc.vertices.size() || b >= desc.vertices.size())
        continue;
      const auto base = static_cast<uint32_t>(_segments.size() * kSides * 2);
      for (uint32_t side = 0; side < kSides; ++side) {
        const uint32_t next = (side + 1) % kSides;
        indices.insert(indices.end(),
                       {base + side, base + kSides + side, base + kSides + next,
                        base + side, base + kSides + next, base + next});
      }
      _segments.push_back({a, b});
    }
  }

  // Two sides, `radius` from the middle, and the edges between them. A point
  // has a corner for each of the texture coordinates it is drawn with.
  void buildSurface(const PhPhysicsDeformableDesc &desc,
                    const std::vector<PhVector2f> &coordinates,
                    const std::vector<uint32_t> &elementCoordinates,
                    std::vector<uint32_t> &indices) {
    const std::vector<uint32_t> surface =
        phPhysicsDeformableSurfaceTriangles(desc);
    std::vector<uint32_t> textured;
    if (!coordinates.empty())
      textured = surfaceTextureCoordinateIndices(desc, elementCoordinates);
    if (textured.size() != surface.size())
      textured.clear();

    std::unordered_map<uint64_t, uint32_t> cornerOf;
    const auto cornerAt = [&](size_t i) {
      const uint32_t coordinate = textured.empty() ? 0 : textured[i];
      const auto [found, isNew] =
          cornerOf.try_emplace(uint64_t{surface[i]} << 32 | coordinate,
                               static_cast<uint32_t>(_corners.size()));
      if (isNew)
        _corners.push_back({surface[i], textured.empty()
                                            ? PhVector2f(PhVector2f::Zero())
                                            : coordinates[coordinate]});
      return found->second;
    };
    struct Edge {
      uint32_t from = 0;
      uint32_t to = 0;
      int count = 0;
    };
    std::map<std::pair<uint32_t, uint32_t>, Edge> edges;
    std::vector<std::array<uint32_t, 3>> faces;
    for (size_t i = 0; i + 2 < surface.size(); i += 3) {
      const auto areThere = [&](const std::vector<uint32_t> &all,
                                size_t count) {
        return std::max({all[i], all[i + 1], all[i + 2]}) < count;
      };
      if (!areThere(surface, desc.vertices.size()))
        continue;
      _triangles.push_back({surface[i], surface[i + 1], surface[i + 2]});
      if (!textured.empty() && !areThere(textured, coordinates.size()))
        continue;
      const std::array<uint32_t, 3> face{cornerAt(i), cornerAt(i + 1),
                                         cornerAt(i + 2)};
      faces.push_back(face);
      for (size_t from = 0; from < 3; ++from) {
        const size_t to = (from + 1) % 3;
        const auto key = std::minmax(surface[i + from], surface[i + to]);
        Edge &edge = edges[{key.first, key.second}];
        if (edge.count++ == 0) {
          edge.from = face[from];
          edge.to = face[to];
        }
      }
    }
    // The other side comes after all of this one.
    const auto back = static_cast<uint32_t>(_corners.size());
    indices.reserve(faces.size() * 6);
    for (const auto &[a, b, c] : faces)
      indices.insert(indices.end(), {a, b, c, back + c, back + b, back + a});
    for (const auto &[_, edge] : edges)
      if (edge.count == 1)
        indices.insert(indices.end(),
                       {edge.from, edge.to, back + edge.to, edge.from,
                        back + edge.to, back + edge.from});
  }

  void putRope(const std::vector<PhVector3f> &points, float radius,
               std::span<PhMesh3d::Vertex> vertices) const {
    static const auto kAround = [] {
      std::array<PhVector2f, kSides> around;
      for (uint32_t side = 0; side < kSides; ++side) {
        const float angle = 2.0f * std::numbers::pi_v<float> *
                            static_cast<float>(side) / kSides;
        around[side] = {std::cos(angle), std::sin(angle)};
      }
      return around;
    }();
    size_t at = 0;
    for (const auto &[a, b] : _segments) {
      const PhVector3f segment = points[b] - points[a];
      // One of no length is not seen, whichever way it goes.
      const PhVector3f direction = segment.squaredNorm() > 1.0e-12f
                                       ? PhVector3f(segment.normalized())
                                       : PhVector3f(PhVector3f::UnitX());
      const PhVector3f reference =
          std::abs(direction.dot(PhVector3f::UnitY())) < 0.9f
              ? PhVector3f::UnitY()
              : PhVector3f::UnitX();
      const PhVector3f tangent = direction.cross(reference).normalized();
      const PhVector3f bitangent = direction.cross(tangent).normalized();
      for (const uint32_t end : {a, b})
        for (const PhVector2f &around : kAround) {
          const PhVector3f normal =
              around.x() * tangent + around.y() * bitangent;
          put(vertices[at++], points[end] + radius * normal, normal, {});
        }
    }
  }

  void putSurface(const std::vector<PhVector3f> &points, float radius,
                  std::span<PhMesh3d::Vertex> vertices) const {
    std::vector<PhVector3f> normals(points.size(), PhVector3f::Zero());
    for (const auto &[a, b, c] : _triangles) {
      const PhVector3f normal =
          (points[b] - points[a]).cross(points[c] - points[a]);
      normals[a] += normal;
      normals[b] += normal;
      normals[c] += normal;
    }
    for (PhVector3f &normal : normals) {
      if (normal.squaredNorm() <= 1e-12f)
        normal = PhVector3f::UnitY();
      else
        normal.normalize();
    }
    const size_t back = _corners.size();
    for (size_t i = 0; i < back; ++i) {
      const auto &[point, coordinate] = _corners[i];
      const PhVector3f &normal = normals[point];
      const PhVector3f out = normal * radius;
      put(vertices[i], points[point] + out, normal, coordinate);
      put(vertices[back + i], points[point] - out, -normal, coordinate);
    }
  }

  static void put(PhMesh3d::Vertex &vertex, const PhVector3f &position,
                  const PhVector3f &normal, const PhVector2f &coordinate) {
    vertex.position = position;
    vertex.normal = normal;
    vertex.color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
    vertex.texCoord = coordinate;
  }

  struct Corner {
    uint32_t point = 0;
    PhVector2f coordinate = PhVector2f::Zero();
  };
  bool _isRope = false;
  std::vector<std::array<uint32_t, 2>> _segments;
  std::vector<std::array<uint32_t, 3>> _triangles; // of the points
  std::vector<Corner> _corners;                    // of one side
  PhByteArray _indices;
  uint32_t _indexCount = 0;
};

} // namespace

struct PhDeformableComponent3d::Impl {
  PhPhysicsDeformableDesc desc;
  std::vector<PhVector3f> displayVertices;
  uint32_t forceMask = 0;
  std::vector<PhVector2f> textureCoordinates;
  std::vector<uint32_t> elementTextureCoordinates;

  std::optional<Shape> shape; // made when it is asked for
  std::shared_ptr<PhMesh3dResource> drawn;
  bool isDrawnAsItIs = false; // `drawn` has the vertices where they are,
  bool isSent = false;        // and the GPU as well

  const std::vector<PhVector3f> &points() const {
    return displayVertices.size() == desc.vertices.size() ? displayVertices
                                                          : desc.vertices;
  }

  void draw() {
    if (shape && isDrawnAsItIs)
      return;
    const bool isOther = !shape;
    if (isOther)
      shape.emplace(desc, textureCoordinates, elementTextureCoordinates);
    isDrawnAsItIs = true;
    auto mesh = shape->meshAt(points(), desc.radius);
    if (!mesh)
      return;
    if (!drawn) {
      drawn = std::make_shared<PhMesh3dResource>();
      drawn->setGpuWritable(true);
    }
    if (isOther || !drawn->moveVertices(mesh))
      drawn->setMesh(std::move(mesh));
    isSent = false;
  }

  // ⚠️ Under the render lock where there is a scene: PhMeshBends3d.
  void send(const PhScene3d *scene) {
    if (!drawn || std::exchange(isSent, true))
      return;
    if (drawn->isGpuReady()) {
      const auto mesh = drawn->mesh();
      if (scene &&
          scene->meshBends().upload(drawn->view(), {mesh->vertexData().data(),
                                                    mesh->vertexData().size()}))
        return;
      drawn->setMesh(mesh);
    }
    // Made with the vertices in them.
    drawn->prepareGpuResources();
  }
};
PhDeformableComponent3d::PhDeformableComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhDeformableComponent3d::~PhDeformableComponent3d() = default;

#define PH_DEFORMABLE_VALUE_ACCESSORS(Type, Name, Field)                       \
  Type PhDeformableComponent3d::Field() const { return _impl->desc.Field; }    \
  void PhDeformableComponent3d::set##Name(Type value) {                        \
    if (_impl->desc.Field == value)                                            \
      return;                                                                  \
    _impl->desc.Field = value;                                                 \
    notifyPropertyChanged(#Field);                                             \
  }

PH_DEFORMABLE_VALUE_ACCESSORS(float, Mass, mass)
PH_DEFORMABLE_VALUE_ACCESSORS(uint32_t, Layer, layer)
PH_DEFORMABLE_VALUE_ACCESSORS(uint32_t, Mask, mask)
PH_DEFORMABLE_VALUE_ACCESSORS(int, ContactDimensions, contactDimensions)
PH_DEFORMABLE_VALUE_ACCESSORS(float, ContactMargin, contactMargin)
PH_DEFORMABLE_VALUE_ACCESSORS(float, ContactGap, contactGap)
PH_DEFORMABLE_VALUE_ACCESSORS(int, ContactPriority, contactPriority)
PH_DEFORMABLE_VALUE_ACCESSORS(bool, InternalCollision, internalCollision)
PH_DEFORMABLE_VALUE_ACCESSORS(bool, IntersectionFreeContact,
                              intersectionFreeContact)
PH_DEFORMABLE_VALUE_ACCESSORS(PhPhysicsDeformableSide, AdhesionSide,
                              adhesionSide)
PH_DEFORMABLE_VALUE_ACCESSORS(PhPhysicsDeformableSelfCollision, SelfCollision,
                              selfCollision)
PH_DEFORMABLE_VALUE_ACCESSORS(PhPhysicsDeformableEquality, Equality, equality)
PH_DEFORMABLE_VALUE_ACCESSORS(float, EdgeStiffness, edgeStiffness)
PH_DEFORMABLE_VALUE_ACCESSORS(float, EdgeDamping, edgeDamping)
PH_DEFORMABLE_VALUE_ACCESSORS(float, Young, young)
PH_DEFORMABLE_VALUE_ACCESSORS(float, Poisson, poisson)
PH_DEFORMABLE_VALUE_ACCESSORS(float, Thickness, thickness)
PH_DEFORMABLE_VALUE_ACCESSORS(float, ElasticDamping, elasticDamping)
PH_DEFORMABLE_VALUE_ACCESSORS(float, VertexDamping, vertexDamping)
PH_DEFORMABLE_VALUE_ACCESSORS(PhPhysicsDeformableElastic2d, Elastic2d,
                              elastic2d)
PH_DEFORMABLE_VALUE_ACCESSORS(PhPhysicsDeformableSection, Section, section)
PH_DEFORMABLE_VALUE_ACCESSORS(float, Shear, shear)
PH_DEFORMABLE_VALUE_ACCESSORS(PhPhysicsDeformableDof, Dof, dof)
PH_DEFORMABLE_VALUE_ACCESSORS(bool, Planar, planar)

#undef PH_DEFORMABLE_VALUE_ACCESSORS

float PhDeformableComponent3d::adhesion() const { return _impl->desc.adhesion; }

void PhDeformableComponent3d::setAdhesion(float adhesion) {
  adhesion = std::max(0.0f, adhesion);
  if (_impl->desc.adhesion == adhesion)
    return;
  _impl->desc.adhesion = adhesion;
  notifyPropertyChanged("adhesion");
}

PhVector2f PhDeformableComponent3d::sectionSize() const {
  return _impl->desc.sectionSize;
}

void PhDeformableComponent3d::setSectionSize(const PhVector2f &size) {
  const PhVector2f clamped(std::max(size.x(), 0.0f), std::max(size.y(), 0.0f));
  if (_impl->desc.sectionSize == clamped)
    return;
  _impl->desc.sectionSize = clamped;
  notifyPropertyChanged("sectionSize");
}

PhVector2f PhDeformableComponent3d::yieldStrain() const {
  return _impl->desc.yieldStrain;
}

void PhDeformableComponent3d::setYieldStrain(const PhVector2f &strain) {
  const PhVector2f clamped(std::max(strain.x(), 0.0f),
                           std::max(strain.y(), 0.0f));
  if (_impl->desc.yieldStrain == clamped)
    return;
  _impl->desc.yieldStrain = clamped;
  notifyPropertyChanged("yieldStrain");
}

PhVector3i PhDeformableComponent3d::cellCount() const {
  return _impl->desc.cellCount;
}
void PhDeformableComponent3d::setCellCount(const PhVector3i &count) {
  const PhVector3i clamped(std::max(count.x(), 1), std::max(count.y(), 1),
                           std::max(count.z(), 1));
  if (_impl->desc.cellCount == clamped)
    return;
  _impl->desc.cellCount = clamped;
  notifyPropertyChanged("cellCount");
}

int PhDeformableComponent3d::dimension() const { return _impl->desc.dimension; }
void PhDeformableComponent3d::setDimension(int dimension) {
  dimension = std::clamp(dimension, 1, 3);
  if (_impl->desc.dimension == dimension)
    return;
  _impl->desc.dimension = dimension;
  _impl->shape.reset();
  notifyPropertyChanged("dimension");
}

float PhDeformableComponent3d::radius() const { return _impl->desc.radius; }
void PhDeformableComponent3d::setRadius(float radius) {
  radius = std::max(0.0f, radius);
  if (_impl->desc.radius == radius)
    return;
  _impl->desc.radius = radius;
  _impl->isDrawnAsItIs = false;
  notifyPropertyChanged("radius");
}

const std::vector<PhVector3f> &PhDeformableComponent3d::vertices() const {
  return _impl->desc.vertices;
}

void PhDeformableComponent3d::setVertices(std::vector<PhVector3f> vertices) {
  _impl->desc.vertices = std::move(vertices);
  _impl->displayVertices = _impl->desc.vertices;
  _impl->shape.reset();
  notifyPropertyChanged("vertices");
}

const std::vector<PhVector3f> &PhDeformableComponent3d::restVertices() const {
  return _impl->desc.restVertices;
}

void PhDeformableComponent3d::setRestVertices(
    std::vector<PhVector3f> vertices) {
  _impl->desc.restVertices = std::move(vertices);
  notifyPropertyChanged("restVertices");
}

const std::vector<uint32_t> &PhDeformableComponent3d::elements() const {
  return _impl->desc.elements;
}

void PhDeformableComponent3d::setElements(std::vector<uint32_t> elements) {
  _impl->desc.elements = std::move(elements);
  _impl->shape.reset();
  notifyPropertyChanged("elements");
}

const std::vector<uint32_t> &PhDeformableComponent3d::fixedVertices() const {
  return _impl->desc.fixedVertices;
}

void PhDeformableComponent3d::setFixedVertices(std::vector<uint32_t> vertices) {
  _impl->desc.fixedVertices = std::move(vertices);
  notifyPropertyChanged("fixedVertices");
}

const std::vector<uint32_t> &PhDeformableComponent3d::softPins() const {
  return _impl->desc.softPins;
}

void PhDeformableComponent3d::setSoftPins(std::vector<uint32_t> vertices) {
  std::ranges::sort(vertices);
  vertices.erase(std::unique(vertices.begin(), vertices.end()), vertices.end());
  _impl->desc.softPins = std::move(vertices);
  notifyPropertyChanged("softPins");
}

const std::vector<PhPhysicsDeformablePin> &
PhDeformableComponent3d::pins() const {
  return _impl->desc.pins;
}

void PhDeformableComponent3d::setPins(
    std::vector<PhPhysicsDeformablePin> pins) {
  _impl->desc.pins = std::move(pins);
  notifyPropertyChanged("pins");
}

const std::vector<PhPhysicsDeformableControlPin> &
PhDeformableComponent3d::controlPins() const {
  return _impl->desc.controlPins;
}

void PhDeformableComponent3d::setControlPins(
    std::vector<PhPhysicsDeformableControlPin> pins) {
  _impl->desc.controlPins = std::move(pins);
  notifyPropertyChanged("controlPins");
}

const std::vector<uint32_t> &PhDeformableComponent3d::softControlPins() const {
  return _impl->desc.softControlPins;
}

void PhDeformableComponent3d::setSoftControlPins(
    std::vector<uint32_t> controlPoints) {
  std::ranges::sort(controlPoints);
  controlPoints.erase(std::unique(controlPoints.begin(), controlPoints.end()),
                      controlPoints.end());
  _impl->desc.softControlPins = std::move(controlPoints);
  notifyPropertyChanged("softControlPins");
}

const std::vector<PhVector2f> &
PhDeformableComponent3d::textureCoordinates() const {
  return _impl->textureCoordinates;
}

void PhDeformableComponent3d::setTextureCoordinates(
    std::vector<PhVector2f> coordinates) {
  _impl->textureCoordinates = std::move(coordinates);
  _impl->shape.reset();
  notifyPropertyChanged("textureCoordinates");
}

const std::vector<uint32_t> &
PhDeformableComponent3d::elementTextureCoordinates() const {
  return _impl->elementTextureCoordinates;
}

void PhDeformableComponent3d::setElementTextureCoordinates(
    std::vector<uint32_t> coordinates) {
  _impl->elementTextureCoordinates = std::move(coordinates);
  _impl->shape.reset();
  notifyPropertyChanged("elementTextureCoordinates");
}

PhVector3f PhDeformableComponent3d::friction() const {
  return _impl->desc.friction;
}
void PhDeformableComponent3d::setFriction(const PhVector3f &friction) {
  _impl->desc.friction = friction;
  notifyPropertyChanged("friction");
}

std::array<float, 2> PhDeformableComponent3d::contactSolref() const {
  return _impl->desc.contactSolref;
}
void PhDeformableComponent3d::setContactSolref(
    const std::array<float, 2> &value) {
  _impl->desc.contactSolref = value;
  notifyPropertyChanged("contactSolref");
}

std::array<float, 5> PhDeformableComponent3d::contactSolimp() const {
  return _impl->desc.contactSolimp;
}
void PhDeformableComponent3d::setContactSolimp(
    const std::array<float, 5> &value) {
  _impl->desc.contactSolimp = value;
  notifyPropertyChanged("contactSolimp");
}

std::array<float, 2> PhDeformableComponent3d::edgeSolref() const {
  return _impl->desc.edgeSolref;
}
void PhDeformableComponent3d::setEdgeSolref(const std::array<float, 2> &value) {
  _impl->desc.edgeSolref = value;
  notifyPropertyChanged("edgeSolref");
}

std::array<float, 2> PhDeformableComponent3d::softPinSolref() const {
  return _impl->desc.softPinSolref;
}
void PhDeformableComponent3d::setSoftPinSolref(
    const std::array<float, 2> &value) {
  _impl->desc.softPinSolref = value;
  notifyPropertyChanged("softPinSolref");
}

std::array<float, 5> PhDeformableComponent3d::softPinSolimp() const {
  return _impl->desc.softPinSolimp;
}
void PhDeformableComponent3d::setSoftPinSolimp(
    const std::array<float, 5> &value) {
  _impl->desc.softPinSolimp = value;
  notifyPropertyChanged("softPinSolimp");
}

std::array<float, 5> PhDeformableComponent3d::edgeSolimp() const {
  return _impl->desc.edgeSolimp;
}
void PhDeformableComponent3d::setEdgeSolimp(const std::array<float, 5> &value) {
  _impl->desc.edgeSolimp = value;
  notifyPropertyChanged("edgeSolimp");
}

PhPhysicsDeformableDesc PhDeformableComponent3d::buildPhysicsDesc() const {
  PhPhysicsDeformableDesc result = _impl->desc;
  result.deformableId = id();
  if (auto *owner = node()) {
    result.nodeId = owner->id();
    result.worldTransform = PhTransformf(owner->worldMatrix());
  }
  return result;
}

uint64_t PhDeformableComponent3d::described() {
  PhHash::Stream stream;
  stream << propertyRevision() << isReplayed();
  if (const PhNode3d *owner = node())
    stream << owner->worldMatrix();
  return stream.value();
}

std::optional<PhPhysicsDeformableDesc> PhDeformableComponent3d::describe() {
  if (isReplayed())
    return std::nullopt;
  return buildPhysicsDesc();
}

bool PhDeformableComponent3d::isCalled(std::string_view shapeId) const {
  return shapeId.empty() || shapeId == id();
}

uint32_t PhDeformableComponent3d::forceMask() const { return _impl->forceMask; }

void PhDeformableComponent3d::setForceMask(uint32_t mask) {
  if (_impl->forceMask == mask)
    return;
  _impl->forceMask = mask;
  notifyPropertyChanged("forceMask");
}

std::vector<PhVector3f> PhDeformableComponent3d::worldVertices() const {
  std::vector<PhVector3f> vertices =
      _impl->displayVertices.size() == _impl->desc.vertices.size()
          ? _impl->displayVertices
          : _impl->desc.vertices;
  if (node()) {
    const PhMatrix4f world = node()->worldMatrix();
    for (PhVector3f &p : vertices) {
      const PhVector4f at(world * PhVector4f(p.x(), p.y(), p.z(), 1.0f));
      p = {at.x(), at.y(), at.z()};
    }
  }
  return vertices;
}

void PhDeformableComponent3d::applyWorldVertices(
    const std::vector<PhVector3f> &vertices) {
  if (!node() || vertices.size() != _impl->desc.vertices.size())
    return;
  const PhMatrix4f inverse = node()->worldMatrix().inverse();
  std::vector<PhVector3f> &shown = _impl->displayVertices;
  bool isAny = shown.size() != vertices.size();
  shown.resize(vertices.size());
  for (size_t i = 0; i < vertices.size(); ++i) {
    const auto &p = vertices[i];
    const PhVector4f local(inverse * PhVector4f(p.x(), p.y(), p.z(), 1.0f));
    const PhVector3f at(local.x(), local.y(), local.z());
    if (!isAny && at == shown[i])
      continue;
    isAny = true;
    shown[i] = at;
  }
  // What came to rest is drawn as it was. The rest is drawn once a frame, with
  // the content, however many steps physics takes until then.
  if (isAny)
    _impl->isDrawnAsItIs = false;
}

PhMesh3dResource *PhDeformableComponent3d::deformedMesh() const {
  _impl->draw();
  return _impl->drawn.get();
}

void PhDeformableComponent3d::sendMesh() const {
  _impl->draw();
  const PhNode3d *owner = node();
  _impl->send(owner ? dynamic_cast<const PhScene3d *>(owner->scene())
                    : nullptr);
}

void PhDeformableComponent3d::lateUpdateContent() {
  // What modifiers make of it is drawn in its place.
  if (const PhNode3d *owner = node();
      owner && owner->getComponent<PhMeshComponent3d>() &&
      !PhMeshModifierComponent3d::resultOn(*owner))
    sendMesh();
}

void PhDeformableComponent3d::onLoad() {
  _impl->drawn.reset();
  _impl->shape.reset();
}
PH_REGISTRATION {
  PhEnum<PhPhysicsDeformableSelfCollision>("PhysicsDeformableSelfCollision")
      .module("Scene3d")
      .value("None", PhPhysicsDeformableSelfCollision::None)
      .value("Narrow", PhPhysicsDeformableSelfCollision::Narrow)
      .value("Bvh", PhPhysicsDeformableSelfCollision::Bvh)
      .value("Sap", PhPhysicsDeformableSelfCollision::Sap)
      .value("Automatic", PhPhysicsDeformableSelfCollision::Automatic);
  PhEnum<PhPhysicsDeformableElastic2d>("PhysicsDeformableElastic2d")
      .module("Scene3d")
      .value("None", PhPhysicsDeformableElastic2d::None)
      .value("Bend", PhPhysicsDeformableElastic2d::Bend)
      .value("Stretch", PhPhysicsDeformableElastic2d::Stretch)
      .value("Both", PhPhysicsDeformableElastic2d::Both);
  PhEnum<PhPhysicsDeformableSection>("PhysicsDeformableSection")
      .module("Scene3d")
      .value("Circle", PhPhysicsDeformableSection::Circle)
      .value("Box", PhPhysicsDeformableSection::Box);
  PhEnum<PhPhysicsDeformableSide>("PhysicsDeformableSide")
      .module("Scene3d")
      .value("Both", PhPhysicsDeformableSide::Both)
      .value("Front", PhPhysicsDeformableSide::Front)
      .value("Back", PhPhysicsDeformableSide::Back);
  PhEnum<PhPhysicsDeformableDof>("PhysicsDeformableDof")
      .module("Scene3d")
      .value("Vertex", PhPhysicsDeformableDof::Vertex)
      .value("Radial", PhPhysicsDeformableDof::Radial)
      .value("Trilinear", PhPhysicsDeformableDof::Trilinear)
      .value("Quadratic", PhPhysicsDeformableDof::Quadratic);
  PhEnum<PhPhysicsDeformableEquality>("PhysicsDeformableEquality")
      .module("Scene3d")
      .value("None", PhPhysicsDeformableEquality::None)
      .value("Edge", PhPhysicsDeformableEquality::Edge)
      .value("Vertex", PhPhysicsDeformableEquality::Vertex)
      .value("Strain", PhPhysicsDeformableEquality::Strain);
  PhType<PhDeformableComponent3d>("DeformableComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Deformable")
      .typeMeta(PhMeta::PresetCategory, "Physics")
      .typeMeta(PhMeta::RequiresFeature, "Deformables")
      .property("dimension", &PhDeformableComponent3d::dimension,
                &PhDeformableComponent3d::setDimension)
      .property("dof", &PhDeformableComponent3d::dof,
                &PhDeformableComponent3d::setDof)
      .property("cellCount", &PhDeformableComponent3d::cellCount,
                &PhDeformableComponent3d::setCellCount)
      .property("planar", &PhDeformableComponent3d::planar,
                &PhDeformableComponent3d::setPlanar)
      .property("vertices", &PhDeformableComponent3d::vertices,
                &PhDeformableComponent3d::setVertices)
      .property("restVertices", &PhDeformableComponent3d::restVertices,
                &PhDeformableComponent3d::setRestVertices)
      .property("elements", &PhDeformableComponent3d::elements,
                &PhDeformableComponent3d::setElements)
      .property("fixedVertices", &PhDeformableComponent3d::fixedVertices,
                &PhDeformableComponent3d::setFixedVertices)
      .property("pins", &PhDeformableComponent3d::pins,
                &PhDeformableComponent3d::setPins)
      .property("softPins", &PhDeformableComponent3d::softPins,
                &PhDeformableComponent3d::setSoftPins)
      .property("controlPins", &PhDeformableComponent3d::controlPins,
                &PhDeformableComponent3d::setControlPins)
      .property("softControlPins", &PhDeformableComponent3d::softControlPins,
                &PhDeformableComponent3d::setSoftControlPins)
      .property("softPinSolref", &PhDeformableComponent3d::softPinSolref,
                &PhDeformableComponent3d::setSoftPinSolref)
      .property("softPinSolimp", &PhDeformableComponent3d::softPinSolimp,
                &PhDeformableComponent3d::setSoftPinSolimp)
      .property("textureCoordinates",
                &PhDeformableComponent3d::textureCoordinates,
                &PhDeformableComponent3d::setTextureCoordinates)
      .property("elementTextureCoordinates",
                &PhDeformableComponent3d::elementTextureCoordinates,
                &PhDeformableComponent3d::setElementTextureCoordinates)
      .property("mass", &PhDeformableComponent3d::mass,
                &PhDeformableComponent3d::setMass)
      .property("radius", &PhDeformableComponent3d::radius,
                &PhDeformableComponent3d::setRadius)
      .property("layer", &PhDeformableComponent3d::layer,
                &PhDeformableComponent3d::setLayer)
      .property("mask", &PhDeformableComponent3d::mask,
                &PhDeformableComponent3d::setMask)
      .property("forceMask", &PhDeformableComponent3d::forceMask,
                &PhDeformableComponent3d::setForceMask)
      .meta(PhMeta::RequiresFeature, "Forces")
      .meta(PhMeta::Description,
            "Which of the scene's Particle Forces move it, a bit for each "
            "group; 0 for none. They move each part of it as they are there, "
            "a heavy one as fast as a light one. A Kill in its middle switches "
            "its node off until the scene stops.")
      .property("contactDimensions",
                &PhDeformableComponent3d::contactDimensions,
                &PhDeformableComponent3d::setContactDimensions)
      .property("friction", &PhDeformableComponent3d::friction,
                &PhDeformableComponent3d::setFriction)
      .property("contactSolref", &PhDeformableComponent3d::contactSolref,
                &PhDeformableComponent3d::setContactSolref)
      .property("contactSolimp", &PhDeformableComponent3d::contactSolimp,
                &PhDeformableComponent3d::setContactSolimp)
      .property("contactMargin", &PhDeformableComponent3d::contactMargin,
                &PhDeformableComponent3d::setContactMargin)
      .property("contactGap", &PhDeformableComponent3d::contactGap,
                &PhDeformableComponent3d::setContactGap)
      .property("contactPriority", &PhDeformableComponent3d::contactPriority,
                &PhDeformableComponent3d::setContactPriority)
      .property("internalCollision",
                &PhDeformableComponent3d::internalCollision,
                &PhDeformableComponent3d::setInternalCollision)
      .property("intersectionFreeContact",
                &PhDeformableComponent3d::intersectionFreeContact,
                &PhDeformableComponent3d::setIntersectionFreeContact)
      .property("adhesion", &PhDeformableComponent3d::adhesion,
                &PhDeformableComponent3d::setAdhesion)
      .property("adhesionSide", &PhDeformableComponent3d::adhesionSide,
                &PhDeformableComponent3d::setAdhesionSide)
      .property("selfCollision", &PhDeformableComponent3d::selfCollision,
                &PhDeformableComponent3d::setSelfCollision)
      .property("equality", &PhDeformableComponent3d::equality,
                &PhDeformableComponent3d::setEquality)
      .property("edgeSolref", &PhDeformableComponent3d::edgeSolref,
                &PhDeformableComponent3d::setEdgeSolref)
      .property("edgeSolimp", &PhDeformableComponent3d::edgeSolimp,
                &PhDeformableComponent3d::setEdgeSolimp)
      .property("edgeStiffness", &PhDeformableComponent3d::edgeStiffness,
                &PhDeformableComponent3d::setEdgeStiffness)
      .property("edgeDamping", &PhDeformableComponent3d::edgeDamping,
                &PhDeformableComponent3d::setEdgeDamping)
      .property("young", &PhDeformableComponent3d::young,
                &PhDeformableComponent3d::setYoung)
      .property("poisson", &PhDeformableComponent3d::poisson,
                &PhDeformableComponent3d::setPoisson)
      .property("thickness", &PhDeformableComponent3d::thickness,
                &PhDeformableComponent3d::setThickness)
      .property("elasticDamping", &PhDeformableComponent3d::elasticDamping,
                &PhDeformableComponent3d::setElasticDamping)
      .property("vertexDamping", &PhDeformableComponent3d::vertexDamping,
                &PhDeformableComponent3d::setVertexDamping)
      .property("elastic2d", &PhDeformableComponent3d::elastic2d,
                &PhDeformableComponent3d::setElastic2d)
      .property("section", &PhDeformableComponent3d::section,
                &PhDeformableComponent3d::setSection)
      .property("sectionSize", &PhDeformableComponent3d::sectionSize,
                &PhDeformableComponent3d::setSectionSize)
      .property("shear", &PhDeformableComponent3d::shear,
                &PhDeformableComponent3d::setShear)
      .property("yieldStrain", &PhDeformableComponent3d::yieldStrain,
                &PhDeformableComponent3d::setYieldStrain);
}
