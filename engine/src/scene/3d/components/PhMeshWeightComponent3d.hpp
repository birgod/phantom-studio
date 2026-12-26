#pragma once

#include "render/PhFalloff.hpp"
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"

#include <memory>
#include <type_traits>
#include <vector>

// What says how much of the changes after it each point gets.
enum class PhMeshWeightSource {
  Area,    // by where it is
  Noise,   // here more, there less, and it may go on by itself
  Picture, // by how bright a picture is there
};

// How it goes together with the weight there was.
enum class PhMeshWeightMix { Multiply, Add, Subtract };

// How much of what the modifiers after this one do each point of the mesh gets:
// none of it at 0, all of it at 1. They go by it until the last of them, and a
// further one of these changes it again. The points keep their weights as they
// are moved; where a modifier makes other triangles it is done to all of the
// mesh, and the points there are then are weighed anew.
class PH_API PhMeshWeightComponent3d : public PhMeshModifierComponent3d {
public:
  PhMeshWeightComponent3d();
  ~PhMeshWeightComponent3d() override;

  PhMeshWeightSource source() const { return _source; }
  void setSource(PhMeshWeightSource source);
  PhMeshWeightMix mix() const { return _mix; }
  void setMix(PhMeshWeightMix mix) { change(_mix, mix, "mix"); }
  bool inverted() const { return _inverted; }
  void setInverted(bool inverted) { change(_inverted, inverted, "invert"); }
  float strength() const { return _strength; }
  void setStrength(float share);

  // The area lies about this node, or about the mesh's own with none.
  PhRef<PhNode3d> where() const;
  void setWhere(PhRef<PhNode3d> where);
  const PhFalloff &falloff() const { return _falloff; }
  using PhMeshModifierComponent3d::change;
  template <typename T>
  void change(T PhFalloff::*member, const std::type_identity_t<T> &value,
              const char *property) {
    PhMeshModifierComponent3d::change(_falloff.*member, value, property);
  }
  void setFalloffCurve(const PhAnimationChannel &curve);
  bool hasArea() const { return _source == PhMeshWeightSource::Area; }
  bool isLinear() const {
    return hasArea() && _falloff.area == PhFalloffArea::Linear;
  }
  bool isSphere() const {
    return hasArea() && _falloff.area == PhFalloffArea::Sphere;
  }
  bool isBox() const {
    return hasArea() && _falloff.area == PhFalloffArea::Box;
  }
  float radius() const { return _radius; }
  void setRadius(float metres);
  PhVector3f boxSize() const { return _boxSize; }
  void setBoxSize(const PhVector3f &size);
  float length() const { return _length; }
  void setLength(float metres);

  float size() const { return _size; }
  void setSize(float metres);
  float contrast() const { return _contrast; }
  void setContrast(float share);
  float speed() const { return _speed; }
  void setSpeed(float perSecond) {
    PhMeshModifierComponent3d::change(_speed, perSecond, "speed");
  }
  int seed() const { return _seed; }
  void setSeed(int seed) {
    PhMeshModifierComponent3d::change(_seed, seed, "seed");
  }

  PhRef<PhTextureResource> picture() const;
  void setPicture(PhRef<PhTextureResource> picture);

  bool hasLiveContent() const override;
  void renderGizmo(const PhEditorDrawContext &context) override;

protected:
  bool lookAround() override;
  Mesh modify(const Mesh &mesh) override { return mesh; }
  bool weighs() const override { return true; }
  std::vector<float> weigh(const PhMesh3d &mesh,
                           const std::vector<float> *before) override;

private:
  // Half the way through the area, along its frame's axes.
  PhVector3f halfSize() const;

  PhMeshWeightSource _source = PhMeshWeightSource::Area;
  PhMeshWeightMix _mix = PhMeshWeightMix::Multiply;
  bool _inverted = false;
  float _strength = 1.0f;

  PhRef<PhNode3d> _where;
  PhFalloff _falloff;
  float _radius = 0.5f;
  PhVector3f _boxSize{1.0f, 1.0f, 1.0f};
  float _length = 1.0f;
  // From the mesh's own space into the area's, as of the last step.
  PhMatrix4f _toArea = PhMatrix4f::Identity();

  float _size = 0.5f;
  float _contrast = 0.5f;
  float _speed = 0.0f;
  int _seed = 0;
  double _time = 0.0;

  PhRef<PhTextureResource> _picture;
  std::shared_ptr<const PhImage> _image;
};
