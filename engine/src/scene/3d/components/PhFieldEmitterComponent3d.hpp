#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMeshSurfaceTable.hpp"
#include "render/PhVolumeSolver.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <memory>
#include <optional>

class PhNode3d;
struct PhDistanceField;

enum class PhFieldEmitterShape { Sphere, Box };

// Lets smoke and warmth into the Volume Fields it is in, or blows in them. The
// node's scale stretches its shape and leaves the rest as it is.
//
// With a source it comes off what another node shows in place of the shape: all
// over its mesh, bent as it is drawn, or round each of its particles, or of the
// points of its cloud or its sensor. Of a Solid it fills the inside.
class PH_API PhFieldEmitterComponent3d : public PhComponent3d {
public:
  PhFieldEmitterComponent3d();
  ~PhFieldEmitterComponent3d() override;

  PhFieldEmitterShape shape() const { return _shape; }
  void setShape(PhFieldEmitterShape shape);
  float radius() const { return _radius; }
  void setRadius(float radius);
  const PhVector3f &boxSize() const { return _boxSize; }
  void setBoxSize(const PhVector3f &size);
  float softness() const { return _softness; }
  void setSoftness(float softness);

  PhRef<PhNode3d> source() const { return _source; }
  void setSource(PhRef<PhNode3d> source);
  // How far from it smoke comes, in metres: a cell of the field's smoke at
  // least, and three at most.
  float reach() const { return _reach; }
  void setReach(float metres);
  // How much of the particles' own velocity it adds to its own.
  float follow() const { return _follow; }
  void setFollow(float part);
  // How fast out of the mesh or the Solid, in metres per second.
  float outward() const { return _outward; }
  void setOutward(float speed);

  float density() const { return _density; }
  void setDensity(float density);
  const PhColor &color() const { return _color; }
  void setColor(const PhColor &color);
  float heat() const { return _heat; }
  void setHeat(float heat);
  // In the node's frame.
  const PhVector3f &velocity() const { return _velocity; }
  void setVelocity(const PhVector3f &velocity);
  float grip() const { return _grip; }
  void setGrip(float grip);

  // Bits: it is for the fields that share one of them
  // (PhVolumeFieldComponent3d::emitterMask).
  uint32_t group() const { return _group; }
  void setGroup(uint32_t group);

  // As it is now for a field whose box, `size` about 0, `field` takes to the
  // world. Nothing when none of it is in there, which of a source is not
  // looked at, or when the source shows nothing. What it names on the GPU is
  // held until it is asked again.
  std::optional<PhVolumeSolver::Source> in(const PhMatrix4f &field,
                                           const PhVector3f &size);

  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

private:
  template <typename T>
  void change(T &held, const T &value, const char *property);
  // Its shape with the node's scale taken in, and its frame without.
  struct Placed {
    PhVector3f halfSize;
    PhMatrix4f matrix;
  };
  Placed placed() const;
  // What the source shows; `toBox` takes the world to the field's box.
  bool scatter(PhNode3d &shown, const PhMatrix4f &toBox,
               PhVolumeSolver::Source &source);

  PhFieldEmitterShape _shape = PhFieldEmitterShape::Sphere;
  float _radius = 0.2f;
  PhVector3f _boxSize{0.4f, 0.4f, 0.4f};
  float _softness = 0.5f;
  float _density = 4.0f;
  PhColor _color{1.0f, 1.0f, 1.0f, 1.0f};
  float _heat = 4.0f;
  PhVector3f _velocity{0.0f, 0.0f, 0.0f};
  float _grip = 0.0f;
  uint32_t _group = 1;
  PhRef<PhNode3d> _source;
  float _reach = 0.05f;
  float _follow = 1.0f;
  float _outward = 0.0f;
  PhMeshSurfaceTable _surface;
  PhMesh3dResource::View _mesh;
  std::shared_ptr<PhGpuBuffer> _points;
  // A Solid's, and how far in its deepest place is.
  std::shared_ptr<const PhDistanceField> _field;
  float _deepest = 0.0f;
};
