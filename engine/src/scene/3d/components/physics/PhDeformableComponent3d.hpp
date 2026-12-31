#pragma once

#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/components/physics/PhSimulatedShape3d.hpp"

#include <memory>
#include <optional>
#include <string_view>
#include <vector>

class PhMesh3dResource;

// Editable deformable topology and material parameters. The component owns the
// logical vertices and the render skin made from them, which the Mesh
// component on the same node draws.
class PH_API PhDeformableComponent3d : public PhComponent3d,
                                       public PhSimulatedShape3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhDeformableComponent3d();
  ~PhDeformableComponent3d() override;

  PhDeformableComponent3d(const PhDeformableComponent3d &) = delete;
  PhDeformableComponent3d &operator=(const PhDeformableComponent3d &) = delete;

  bool changesMesh() const override { return true; }

  int dimension() const;
  void setDimension(int dimension);
  PhPhysicsDeformableDof dof() const;
  void setDof(PhPhysicsDeformableDof dof);
  // Interpolation cells along each axis of the bounding box.
  PhVector3i cellCount() const;
  void setCellCount(const PhVector3i &count);
  // The vertices keep to the plane the deformable is authored in.
  bool planar() const;
  void setPlanar(bool planar);
  const std::vector<PhVector3f> &vertices() const;
  void setVertices(std::vector<PhVector3f> vertices);
  // Where the same vertices are at rest, for a deformable that starts out
  // deformed. Empty has it start at rest.
  const std::vector<PhVector3f> &restVertices() const;
  void setRestVertices(std::vector<PhVector3f> vertices);
  const std::vector<uint32_t> &elements() const;
  void setElements(std::vector<uint32_t> elements);
  const std::vector<uint32_t> &fixedVertices() const;
  void setFixedVertices(std::vector<uint32_t> vertices);
  const std::vector<PhPhysicsDeformablePin> &pins() const;
  void setPins(std::vector<PhPhysicsDeformablePin> pins);
  // Of the fixed and pinned vertices, the ones held by a constraint that can
  // give rather than welded in place.
  const std::vector<uint32_t> &softPins() const;
  void setSoftPins(std::vector<uint32_t> vertices);
  const std::vector<PhPhysicsDeformableControlPin> &controlPins() const;
  void setControlPins(std::vector<PhPhysicsDeformableControlPin> pins);
  // Of the control pins, the ones held by a constraint that can give.
  const std::vector<uint32_t> &softControlPins() const;
  void setSoftControlPins(std::vector<uint32_t> controlPoints);
  const std::vector<PhVector2f> &textureCoordinates() const;
  void setTextureCoordinates(std::vector<PhVector2f> coordinates);
  const std::vector<uint32_t> &elementTextureCoordinates() const;
  void setElementTextureCoordinates(std::vector<uint32_t> coordinates);
  float mass() const;
  void setMass(float mass);
  float radius() const;
  void setRadius(float radius);

  uint32_t layer() const;
  void setLayer(uint32_t layer);
  uint32_t mask() const;
  void setMask(uint32_t mask);
  int contactDimensions() const;
  void setContactDimensions(int dimensions);
  PhVector3f friction() const;
  void setFriction(const PhVector3f &friction);
  std::array<float, 2> contactSolref() const;
  void setContactSolref(const std::array<float, 2> &value);
  std::array<float, 5> contactSolimp() const;
  void setContactSolimp(const std::array<float, 5> &value);
  float contactMargin() const;
  void setContactMargin(float margin);
  float contactGap() const;
  void setContactGap(float gap);
  int contactPriority() const;
  void setContactPriority(int priority);
  bool internalCollision() const;
  void setInternalCollision(bool enabled);
  // Solve contact so that surfaces never pass through each other.
  bool intersectionFreeContact() const;
  void setIntersectionFreeContact(bool enabled);
  // The peak stress (N/m^2) with which the surface holds on to what it touches,
  // and the side of a 2D deformable that does. Needs intersectionFreeContact.
  float adhesion() const;
  void setAdhesion(float adhesion);
  PhPhysicsDeformableSide adhesionSide() const;
  void setAdhesionSide(PhPhysicsDeformableSide side);
  PhPhysicsDeformableSelfCollision selfCollision() const;
  void setSelfCollision(PhPhysicsDeformableSelfCollision mode);

  PhPhysicsDeformableEquality equality() const;
  void setEquality(PhPhysicsDeformableEquality equality);
  std::array<float, 2> edgeSolref() const;
  void setEdgeSolref(const std::array<float, 2> &value);
  std::array<float, 2> softPinSolref() const;
  void setSoftPinSolref(const std::array<float, 2> &value);
  std::array<float, 5> softPinSolimp() const;
  void setSoftPinSolimp(const std::array<float, 5> &value);
  std::array<float, 5> edgeSolimp() const;
  void setEdgeSolimp(const std::array<float, 5> &value);
  float edgeStiffness() const;
  void setEdgeStiffness(float stiffness);
  float edgeDamping() const;
  void setEdgeDamping(float damping);
  float young() const;
  void setYoung(float young);
  float poisson() const;
  void setPoisson(float poisson);
  float thickness() const;
  void setThickness(float thickness);
  float elasticDamping() const;
  void setElasticDamping(float damping);
  // Damping on each free vertex's own motion.
  float vertexDamping() const;
  void setVertexDamping(float damping);
  PhPhysicsDeformableElastic2d elastic2d() const;
  void setElastic2d(PhPhysicsDeformableElastic2d mode);
  PhPhysicsDeformableSection section() const;
  void setSection(PhPhysicsDeformableSection section);
  PhVector2f sectionSize() const;
  void setSectionSize(const PhVector2f &size);
  // The shear modulus a 1D deformable twists with, or a 2D one shears in its
  // plane with; zero derives it from young and poisson.
  float shear() const;
  void setShear(float shear);
  // The strain past which stretching (x) and bending (y) stay; zero keeps the
  // deformable elastic.
  PhVector2f yieldStrain() const;
  void setYieldStrain(const PhVector2f &strain);

  // Which of the scene's Particle Forces pull its vertices, each where it is: a
  // bit for each group.
  uint32_t forceMask() const override;
  void setForceMask(uint32_t mask);

  PhPhysicsDeformableDesc buildPhysicsDesc() const;
  uint64_t described() override;
  std::optional<PhPhysicsDeformableDesc> describe() override;
  bool isCalled(std::string_view shapeId) const override;
  // Where its vertices are now.
  std::vector<PhVector3f> worldVertices() const override;
  void applyWorldVertices(const std::vector<PhVector3f> &vertices) override;
  // The body as it is now: the mesh the node's mesh component draws in place
  // of its own (PhMeshComponent3d::drawnMesh); null before there is one.
  // The mesh component keeps the mesh it was given, which is what is saved.
  PhMesh3dResource *deformedMesh() const override;
  // Its vertices are on their way to the GPU (PhScene3d::meshBends), which the
  // scene has done once a frame. For who has the GPU read it before that.
  void sendMesh() const;
  void lateUpdateContent() override;

protected:
  void onLoad() override;
};
