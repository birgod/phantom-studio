#pragma once

#include "core/PhColor.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhVolumeSolver.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <optional>

enum class PhFieldEmitterShape { Sphere, Box };

// Lets smoke and warmth into the Volume Fields it is in, or blows in them. The
// node's scale stretches its shape and leaves the rest as it is.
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
  // world. Nothing when none of it is in there.
  std::optional<PhVolumeSolver::Source> in(const PhMatrix4f &field,
                                           const PhVector3f &size) const;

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
};
