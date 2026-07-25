#include "PhDeformableComponent3d.hpp"
#include "PhByteArray.hpp"
#include "PhMesh3d.hpp"
#include "PhMesh3dResource.hpp"
#include "PhMeshComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <map>

struct PhDeformableComponent3d::Impl {
  PhPhysicsDeformableDesc desc;
  std::vector<PhVector3f> displayVertices;
  std::weak_ptr<PhMesh3dResource> ownedRenderMesh;
};

PhDeformableComponent3d::PhDeformableComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhDeformableComponent3d::~PhDeformableComponent3d() = default;

#define PH_DEFORMABLE_VALUE_ACCESSORS(Type, Name, Field)                       \
  Type PhDeformableComponent3d::get##Name() const {                            \
    return _impl->desc.Field;                                                  \
  }                                                                            \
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
PH_DEFORMABLE_VALUE_ACCESSORS(bool, InternalCollision, internalCollision)
PH_DEFORMABLE_VALUE_ACCESSORS(PhPhysicsDeformableSelfCollision, SelfCollision,
                              selfCollision)
PH_DEFORMABLE_VALUE_ACCESSORS(bool, EdgeEquality, edgeEquality)
PH_DEFORMABLE_VALUE_ACCESSORS(float, EdgeStiffness, edgeStiffness)
PH_DEFORMABLE_VALUE_ACCESSORS(float, EdgeDamping, edgeDamping)
PH_DEFORMABLE_VALUE_ACCESSORS(float, Young, young)
PH_DEFORMABLE_VALUE_ACCESSORS(float, Poisson, poisson)
PH_DEFORMABLE_VALUE_ACCESSORS(float, Thickness, thickness)
PH_DEFORMABLE_VALUE_ACCESSORS(float, ElasticDamping, elasticDamping)
PH_DEFORMABLE_VALUE_ACCESSORS(PhPhysicsDeformableElastic2d, Elastic2d,
                              elastic2d)
PH_DEFORMABLE_VALUE_ACCESSORS(PhPhysicsDeformableDof, Dof, dof)

#undef PH_DEFORMABLE_VALUE_ACCESSORS

int PhDeformableComponent3d::getDimension() const {
  return _impl->desc.dimension;
}
void PhDeformableComponent3d::setDimension(int dimension) {
  dimension = std::clamp(dimension, 1, 3);
  if (_impl->desc.dimension == dimension)
    return;
  _impl->desc.dimension = dimension;
  notifyPropertyChanged("dimension");
  refreshRenderMesh();
}

float PhDeformableComponent3d::getRadius() const { return _impl->desc.radius; }
void PhDeformableComponent3d::setRadius(float radius) {
  radius = std::max(0.0f, radius);
  if (_impl->desc.radius == radius)
    return;
  _impl->desc.radius = radius;
  notifyPropertyChanged("radius");
  refreshRenderMesh();
}

const std::vector<PhVector3f> &PhDeformableComponent3d::getVertices() const {
  return _impl->desc.vertices;
}

void PhDeformableComponent3d::setVertices(std::vector<PhVector3f> vertices) {
  _impl->desc.vertices = std::move(vertices);
  _impl->displayVertices = _impl->desc.vertices;
  notifyPropertyChanged("vertices");
  refreshRenderMesh();
}

const std::vector<uint32_t> &PhDeformableComponent3d::getElements() const {
  return _impl->desc.elements;
}

void PhDeformableComponent3d::setElements(std::vector<uint32_t> elements) {
  _impl->desc.elements = std::move(elements);
  notifyPropertyChanged("elements");
  refreshRenderMesh();
}

PhVector3f PhDeformableComponent3d::getFriction() const {
  return _impl->desc.friction;
}
void PhDeformableComponent3d::setFriction(const PhVector3f &friction) {
  _impl->desc.friction = friction;
  notifyPropertyChanged("friction");
}

std::array<float, 2> PhDeformableComponent3d::getContactSolref() const {
  return _impl->desc.contactSolref;
}
void PhDeformableComponent3d::setContactSolref(
    const std::array<float, 2> &value) {
  _impl->desc.contactSolref = value;
  notifyPropertyChanged("contactSolref");
}

std::array<float, 5> PhDeformableComponent3d::getContactSolimp() const {
  return _impl->desc.contactSolimp;
}
void PhDeformableComponent3d::setContactSolimp(
    const std::array<float, 5> &value) {
  _impl->desc.contactSolimp = value;
  notifyPropertyChanged("contactSolimp");
}

PhPhysicsDeformableDesc PhDeformableComponent3d::buildPhysicsDesc() const {
  PhPhysicsDeformableDesc result = _impl->desc;
  result.deformableId = getId();
  if (auto *node = getNode()) {
    result.nodeId = node->getId();
    result.worldTransform = PhTransformf(node->getWorldMatrix());
  }
  return result;
}

void PhDeformableComponent3d::applyWorldVertices(
    const std::vector<PhVector3f> &vertices) {
  if (!getNode() || vertices.size() != _impl->desc.vertices.size())
    return;
  const PhMatrix4f inverse = getNode()->getWorldMatrix().inverse();
  _impl->displayVertices.resize(vertices.size());
  for (size_t i = 0; i < vertices.size(); ++i) {
    const auto &p = vertices[i];
    const PhVector4f local(inverse * PhVector4f(p.x(), p.y(), p.z(), 1.0f));
    _impl->displayVertices[i] = {local.x(), local.y(), local.z()};
  }
  refreshRenderMesh();
}

void PhDeformableComponent3d::refreshRenderMesh() {
  auto *node = getNode();
  auto *meshComponent =
      node ? node->getComponent<PhMeshComponent3d>() : nullptr;
  if (!meshComponent || _impl->desc.dimension != 2 ||
      _impl->desc.elements.size() < 3 || _impl->desc.vertices.empty())
    return;
  PhMesh3dResource *resource = meshComponent->getMesh().get();
  if (resource != _impl->ownedRenderMesh.lock().get()) {
    auto instanceResource = std::make_shared<PhMesh3dResource>();
    if (resource)
      instanceResource->setMesh(resource->getMesh());
    resource = instanceResource.get();
    _impl->ownedRenderMesh = instanceResource;
    meshComponent->setMesh(
        PhSharedRef<PhMesh3dResource>(std::move(instanceResource)));
  }

  const auto &points =
      _impl->displayVertices.size() == _impl->desc.vertices.size()
          ? _impl->displayVertices
          : _impl->desc.vertices;
  std::vector<PhVector3f> normals(points.size(), PhVector3f::Zero());
  for (size_t i = 0; i + 2 < _impl->desc.elements.size(); i += 3) {
    const uint32_t ia = _impl->desc.elements[i];
    const uint32_t ib = _impl->desc.elements[i + 1];
    const uint32_t ic = _impl->desc.elements[i + 2];
    if (ia >= normals.size() || ib >= normals.size() || ic >= normals.size())
      continue;
    const PhVector3f n =
        (points[ib] - points[ia]).cross(points[ic] - points[ia]);
    normals[ia] += n;
    normals[ib] += n;
    normals[ic] += n;
  }

  const size_t pointCount = points.size();
  std::vector<PhMesh3d::Vertex> vertices(pointCount * 2);
  for (size_t i = 0; i < pointCount; ++i) {
    PhVector3f n = normals[i];
    if (n.squaredNorm() <= 1e-12f)
      n = PhVector3f::UnitY();
    else
      n.normalize();
    vertices[i].position = points[i] + n * _impl->desc.radius;
    vertices[i].normal = n;
    vertices[i].color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
    vertices[pointCount + i].position = points[i] - n * _impl->desc.radius;
    vertices[pointCount + i].normal = -n;
    vertices[pointCount + i].color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  }

  std::vector<uint32_t> indices;
  indices.reserve(_impl->desc.elements.size() * 2);
  struct Edge {
    uint32_t from = 0;
    uint32_t to = 0;
    int count = 0;
  };
  std::map<std::pair<uint32_t, uint32_t>, Edge> edges;
  auto addEdge = [&](uint32_t from, uint32_t to) {
    const auto key = std::minmax(from, to);
    auto &edge = edges[{key.first, key.second}];
    if (edge.count == 0) {
      edge.from = from;
      edge.to = to;
    }
    ++edge.count;
  };
  for (size_t i = 0; i + 2 < _impl->desc.elements.size(); i += 3) {
    const uint32_t a = _impl->desc.elements[i];
    const uint32_t b = _impl->desc.elements[i + 1];
    const uint32_t c = _impl->desc.elements[i + 2];
    if (a >= pointCount || b >= pointCount || c >= pointCount)
      continue;
    indices.insert(indices.end(),
                   {a, b, c, static_cast<uint32_t>(pointCount + c),
                    static_cast<uint32_t>(pointCount + b),
                    static_cast<uint32_t>(pointCount + a)});
    addEdge(a, b);
    addEdge(b, c);
    addEdge(c, a);
  }
  for (const auto &[_, edge] : edges) {
    if (edge.count != 1)
      continue;
    const uint32_t backFrom = static_cast<uint32_t>(pointCount + edge.from);
    const uint32_t backTo = static_cast<uint32_t>(pointCount + edge.to);
    indices.insert(indices.end(),
                   {edge.from, edge.to, backTo, edge.from, backTo, backFrom});
  }

  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  PhMesh3d::PhSubMesh3d subMesh;
  subMesh.indexCount = static_cast<uint32_t>(indices.size());
  mesh->addSubMesh(subMesh);
  resource->setMesh(std::move(mesh));
}

void PhDeformableComponent3d::onLoad() {
  _impl->ownedRenderMesh.reset();
  refreshRenderMesh();
}

PH_REGISTRATION {
  PhEnum<PhPhysicsDeformableSelfCollision>("PhPhysicsDeformableSelfCollision")
      .module("Phantom.Scene3d")
      .value("None", PhPhysicsDeformableSelfCollision::None)
      .value("Narrow", PhPhysicsDeformableSelfCollision::Narrow)
      .value("Bvh", PhPhysicsDeformableSelfCollision::Bvh)
      .value("Sap", PhPhysicsDeformableSelfCollision::Sap)
      .value("Automatic", PhPhysicsDeformableSelfCollision::Automatic);
  PhEnum<PhPhysicsDeformableElastic2d>("PhPhysicsDeformableElastic2d")
      .module("Phantom.Scene3d")
      .value("None", PhPhysicsDeformableElastic2d::None)
      .value("Bend", PhPhysicsDeformableElastic2d::Bend)
      .value("Stretch", PhPhysicsDeformableElastic2d::Stretch)
      .value("Both", PhPhysicsDeformableElastic2d::Both);
  PhEnum<PhPhysicsDeformableDof>("PhPhysicsDeformableDof")
      .module("Phantom.Scene3d")
      .value("Vertex", PhPhysicsDeformableDof::Vertex)
      .value("Trilinear", PhPhysicsDeformableDof::Trilinear)
      .value("Quadratic", PhPhysicsDeformableDof::Quadratic);
  PhType<PhDeformableComponent3d>("PhDeformableComponent3d")
      .module("Phantom.Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Deformable")
      .type_meta(PhMeta::PresetCategory, "Physics")
      .type_meta(PhMeta::RequiresFeature, "Deformables")
      .property("dimension", &PhDeformableComponent3d::getDimension,
                &PhDeformableComponent3d::setDimension)
      .property("dof", &PhDeformableComponent3d::getDof,
                &PhDeformableComponent3d::setDof)
      .property("vertices", &PhDeformableComponent3d::getVertices,
                &PhDeformableComponent3d::setVertices)
      .property("elements", &PhDeformableComponent3d::getElements,
                &PhDeformableComponent3d::setElements)
      .property("mass", &PhDeformableComponent3d::getMass,
                &PhDeformableComponent3d::setMass)
      .property("radius", &PhDeformableComponent3d::getRadius,
                &PhDeformableComponent3d::setRadius)
      .property("layer", &PhDeformableComponent3d::getLayer,
                &PhDeformableComponent3d::setLayer)
      .property("mask", &PhDeformableComponent3d::getMask,
                &PhDeformableComponent3d::setMask)
      .property("contactDimensions",
                &PhDeformableComponent3d::getContactDimensions,
                &PhDeformableComponent3d::setContactDimensions)
      .property("friction", &PhDeformableComponent3d::getFriction,
                &PhDeformableComponent3d::setFriction)
      .property(
          "contactSolref",
          [](const PhDeformableComponent3d &c) {
            const auto value = c.getContactSolref();
            return std::vector<float>(value.begin(), value.end());
          },
          [](PhDeformableComponent3d &c, const std::vector<float> &value) {
            auto result = c.getContactSolref();
            for (size_t i = 0; i < result.size() && i < value.size(); ++i)
              result[i] = value[i];
            c.setContactSolref(result);
          })
      .property(
          "contactSolimp",
          [](const PhDeformableComponent3d &c) {
            const auto value = c.getContactSolimp();
            return std::vector<float>(value.begin(), value.end());
          },
          [](PhDeformableComponent3d &c, const std::vector<float> &value) {
            auto result = c.getContactSolimp();
            for (size_t i = 0; i < result.size() && i < value.size(); ++i)
              result[i] = value[i];
            c.setContactSolimp(result);
          })
      .property("contactMargin", &PhDeformableComponent3d::getContactMargin,
                &PhDeformableComponent3d::setContactMargin)
      .property("contactGap", &PhDeformableComponent3d::getContactGap,
                &PhDeformableComponent3d::setContactGap)
      .property("internalCollision",
                &PhDeformableComponent3d::getInternalCollision,
                &PhDeformableComponent3d::setInternalCollision)
      .property("selfCollision", &PhDeformableComponent3d::getSelfCollision,
                &PhDeformableComponent3d::setSelfCollision)
      .property("edgeEquality", &PhDeformableComponent3d::getEdgeEquality,
                &PhDeformableComponent3d::setEdgeEquality)
      .property("edgeStiffness", &PhDeformableComponent3d::getEdgeStiffness,
                &PhDeformableComponent3d::setEdgeStiffness)
      .property("edgeDamping", &PhDeformableComponent3d::getEdgeDamping,
                &PhDeformableComponent3d::setEdgeDamping)
      .property("young", &PhDeformableComponent3d::getYoung,
                &PhDeformableComponent3d::setYoung)
      .property("poisson", &PhDeformableComponent3d::getPoisson,
                &PhDeformableComponent3d::setPoisson)
      .property("thickness", &PhDeformableComponent3d::getThickness,
                &PhDeformableComponent3d::setThickness)
      .property("elasticDamping", &PhDeformableComponent3d::getElasticDamping,
                &PhDeformableComponent3d::setElasticDamping)
      .property("elastic2d", &PhDeformableComponent3d::getElastic2d,
                &PhDeformableComponent3d::setElastic2d);
}
