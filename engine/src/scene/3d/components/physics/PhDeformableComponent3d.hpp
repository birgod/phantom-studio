#pragma once

#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <vector>

class PhMesh3dResource;

// Editable deformable topology and material parameters. The component owns the
// logical vertices and the render skin made from them, which the Mesh
// component on the same node draws.
class PH_API PhDeformableComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhDeformableComponent3d();
  ~PhDeformableComponent3d() override;

  PhDeformableComponent3d(const PhDeformableComponent3d &) = delete;
  PhDeformableComponent3d &operator=(const PhDeformableComponent3d &) = delete;

  int getDimension() const;
  void setDimension(int dimension);
  PhPhysicsDeformableDof getDof() const;
  void setDof(PhPhysicsDeformableDof dof);
  // Interpolation cells along each axis of the bounding box.
  PhVector3i getCellCount() const;
  void setCellCount(const PhVector3i &count);
  // The vertices keep to the plane the deformable is authored in.
  bool getPlanar() const;
  void setPlanar(bool planar);
  const std::vector<PhVector3f> &getVertices() const;
  void setVertices(std::vector<PhVector3f> vertices);
  // Where the same vertices are at rest, for a deformable that starts out
  // deformed. Empty has it start at rest.
  const std::vector<PhVector3f> &getRestVertices() const;
  void setRestVertices(std::vector<PhVector3f> vertices);
  const std::vector<uint32_t> &getElements() const;
  void setElements(std::vector<uint32_t> elements);
  const std::vector<uint32_t> &getFixedVertices() const;
  void setFixedVertices(std::vector<uint32_t> vertices);
  const std::vector<PhPhysicsDeformablePin> &getPins() const;
  void setPins(std::vector<PhPhysicsDeformablePin> pins);
  // Of the fixed and pinned vertices, the ones held by a constraint that can
  // give rather than welded in place.
  const std::vector<uint32_t> &getSoftPins() const;
  void setSoftPins(std::vector<uint32_t> vertices);
  const std::vector<PhPhysicsDeformableControlPin> &getControlPins() const;
  void setControlPins(std::vector<PhPhysicsDeformableControlPin> pins);
  // Of the control pins, the ones held by a constraint that can give.
  const std::vector<uint32_t> &getSoftControlPins() const;
  void setSoftControlPins(std::vector<uint32_t> controlPoints);
  const std::vector<PhVector2f> &getTextureCoordinates() const;
  void setTextureCoordinates(std::vector<PhVector2f> coordinates);
  const std::vector<uint32_t> &getElementTextureCoordinates() const;
  void setElementTextureCoordinates(std::vector<uint32_t> coordinates);
  float getMass() const;
  void setMass(float mass);
  float getRadius() const;
  void setRadius(float radius);

  uint32_t getLayer() const;
  void setLayer(uint32_t layer);
  uint32_t getMask() const;
  void setMask(uint32_t mask);
  int getContactDimensions() const;
  void setContactDimensions(int dimensions);
  PhVector3f getFriction() const;
  void setFriction(const PhVector3f &friction);
  std::array<float, 2> getContactSolref() const;
  void setContactSolref(const std::array<float, 2> &value);
  std::array<float, 5> getContactSolimp() const;
  void setContactSolimp(const std::array<float, 5> &value);
  float getContactMargin() const;
  void setContactMargin(float margin);
  float getContactGap() const;
  void setContactGap(float gap);
  int getContactPriority() const;
  void setContactPriority(int priority);
  bool getInternalCollision() const;
  void setInternalCollision(bool enabled);
  // Solve contact so that surfaces never pass through each other.
  bool getIntersectionFreeContact() const;
  void setIntersectionFreeContact(bool enabled);
  // The peak stress (N/m^2) with which the surface holds on to what it touches,
  // and the side of a 2D deformable that does. Needs intersectionFreeContact.
  float getAdhesion() const;
  void setAdhesion(float adhesion);
  PhPhysicsDeformableSide getAdhesionSide() const;
  void setAdhesionSide(PhPhysicsDeformableSide side);
  PhPhysicsDeformableSelfCollision getSelfCollision() const;
  void setSelfCollision(PhPhysicsDeformableSelfCollision mode);

  PhPhysicsDeformableEquality getEquality() const;
  void setEquality(PhPhysicsDeformableEquality equality);
  std::array<float, 2> getEdgeSolref() const;
  void setEdgeSolref(const std::array<float, 2> &value);
  std::array<float, 2> getSoftPinSolref() const;
  void setSoftPinSolref(const std::array<float, 2> &value);
  std::array<float, 5> getSoftPinSolimp() const;
  void setSoftPinSolimp(const std::array<float, 5> &value);
  std::array<float, 5> getEdgeSolimp() const;
  void setEdgeSolimp(const std::array<float, 5> &value);
  float getEdgeStiffness() const;
  void setEdgeStiffness(float stiffness);
  float getEdgeDamping() const;
  void setEdgeDamping(float damping);
  float getYoung() const;
  void setYoung(float young);
  float getPoisson() const;
  void setPoisson(float poisson);
  float getThickness() const;
  void setThickness(float thickness);
  float getElasticDamping() const;
  void setElasticDamping(float damping);
  // Damping on each free vertex's own motion.
  float getVertexDamping() const;
  void setVertexDamping(float damping);
  PhPhysicsDeformableElastic2d getElastic2d() const;
  void setElastic2d(PhPhysicsDeformableElastic2d mode);
  PhPhysicsDeformableSection getSection() const;
  void setSection(PhPhysicsDeformableSection section);
  PhVector2f getSectionSize() const;
  void setSectionSize(const PhVector2f &size);
  // The shear modulus a 1D deformable twists with, or a 2D one shears in its
  // plane with; zero derives it from young and poisson.
  float getShear() const;
  void setShear(float shear);
  // The strain past which stretching (x) and bending (y) stay; zero keeps the
  // deformable elastic.
  PhVector2f getYieldStrain() const;
  void setYieldStrain(const PhVector2f &strain);

  PhPhysicsDeformableDesc buildPhysicsDesc() const;
  void applyWorldVertices(const std::vector<PhVector3f> &vertices);
  void refreshRenderMesh();
  // The body as it is now: the mesh the node's mesh component draws in place
  // of its own (PhMeshComponent3d::getDrawnMesh); null before there is one.
  // The mesh component keeps the mesh it was given, which is what is saved.
  PhMesh3dResource *getDeformedMesh() const;

protected:
  void onLoad() override;
};
