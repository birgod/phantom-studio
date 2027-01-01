#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

class PhImage;
class PhMesh3d;
class PhMesh3dResource;
class PhTextureResource;

// Does something to the mesh of its node (PhMeshComponent3d) before it is
// drawn. Several are done in the order they are listed in, each to what the
// one before made of it, after a soft body, blend shapes and a skin have moved
// it -- which is then bent on the CPU, where this happens.
//
// The mesh component keeps its mesh: what is drawn, shadowed, picked and
// outlined is the changed copy (PhMeshComponent3d::drawnMesh), and a collider
// has it where it is told to (PhColliderComponent3d::drawnMesh). Done once per
// step and only when the mesh or a setting changed.
class PH_API PhMeshModifierComponent3d : public PhComponent3d {
public:
  ~PhMeshModifierComponent3d() override;

  bool changesMesh() const override { return true; }

  // What the modifiers of a node make of its mesh; null where there are none,
  // or they have not been at it yet.
  static PhMesh3dResource *resultOn(const PhNode3d &node);
  // The mesh of a node as they make it, now and not as of the last step; null
  // when it has none.
  static std::shared_ptr<PhMesh3d> meshNow(const PhNode3d &node);
  // The same for whoever cannot go on without: waits for what is worked out on
  // the side, where that never was there yet.
  static std::shared_ptr<PhMesh3d> finishedMesh(const PhNode3d &node);

  // A mesh taken apart, for each piece to be moved by itself (Mesh Copies). The
  // modifiers after the one that did it have no part in them.
  struct Pieces {
    // Each once, about the middle of it.
    std::vector<std::shared_ptr<PhMesh3dResource>> shapes;
    // Where they stand in the node's space, and which of the shapes each is.
    std::vector<PhVector3f> places;
    std::vector<uint32_t> shapeOf;
  };
  // Of what a node's modifiers make now; another only when something of it is.
  // Null where none of them takes it apart, or nothing is left.
  static std::shared_ptr<const Pieces> piecesOn(const PhNode3d &node);
  // Whether one of them does.
  static bool hasPieces(const PhNode3d &node);

  void lateUpdateContent() override;

  // What it came to, or why not.
  PhDiagnostic status() const { return _status.get(); }

protected:
  PhMeshModifierComponent3d();
  void onUnload() override;

  using Mesh = std::shared_ptr<PhMesh3d>;
  // The mesh as this makes it, and a word on it through report(). The same one
  // back is no change.
  virtual Mesh modify(const Mesh &mesh) = 0;
  // Looks at what it reads besides its settings; true when that is another.
  virtual bool lookAround() { return false; }
  // Where it is worked out on the side and never was there yet: waits until it
  // is, or that takes too long. False where there is nothing to wait for.
  virtual bool waitForFirst() { return false; }
  // One that makes its own does without a mesh before it, and unless it says
  // that it takes one all the same, it is not asked again for another.
  virtual bool needsMesh() const { return true; }
  virtual bool takesMesh() const { return needsMesh(); }

  // As if a setting were another: it is asked again in the next step.
  void startAgain() { _current = false; }

  // One that changes no mesh, but says how much of what comes after it each of
  // PhMeshModify::verticesOf() gets, 0 to 1, given what was said before it.
  virtual bool weighs() const { return false; }
  virtual std::vector<float> weigh(const PhMesh3d &,
                                   const std::vector<float> *) {
    return {};
  }
  // One that heeds what was said itself, by weights(), and not by going only a
  // part of the way: that needs the triangles there were.
  virtual bool heedsWeights() const { return false; }
  // For each of PhMeshModify::verticesOf(), while modify() is at it; null for
  // all of it.
  const std::vector<float> *weights() const { return _weights.get(); }

  // One that takes the mesh apart: as it is after its last change.
  virtual bool takesApart() const { return false; }
  virtual std::shared_ptr<const Pieces> pieces() { return nullptr; }
  // Those meshes, each where it stands, as that.
  static std::shared_ptr<const Pieces> apart(std::span<const Mesh> meshes);

  // Whether the renderer beside it has a material in that slot.
  bool hasMaterial(uint32_t slot) const;

  void report(PhDiagnostic diagnostic) {
    _status.report(std::move(diagnostic));
  }
  template <typename T> void change(T &held, T value, const char *property) {
    if (held == value)
      return;
    held = std::move(value);
    _current = false;
    notifyPropertyChanged(property);
  }

private:
  using Weights = std::shared_ptr<const std::vector<float>>;
  // The weights of `mesh`, with those `before` it; the same as long as nothing
  // about them is another.
  Weights weightsOn(const Mesh &mesh, const Weights &before);

  PhStatus _status;
  bool _current = false;
  Mesh _source, _made;
  Weights _weights;   // that _made goes by
  size_t _points = 0; // how many it has to be weighed, where there are any
  // What weightsOn() was asked for in this step, and in the one before.
  struct Weighed {
    Mesh mesh;
    Weights before, weights;
    bool isUsed = false;
  };
  std::vector<Weighed> _weighed;
  // Of the last one alone: what is drawn.
  std::shared_ptr<PhMesh3dResource> _drawn;
};

// Four triangles for each, over and over, on a surface drawn smooth or on the
// one there is: what Displace, Twist and the like need to work on.
class PH_API PhMeshSubdivideComponent3d : public PhMeshModifierComponent3d {
public:
  int levels() const { return _levels; }
  void setLevels(int levels);
  bool round() const { return _round; }
  void setRound(bool round) { change(_round, round, "round"); }
  float crease() const { return _crease; }
  void setCrease(float degrees);

protected:
  Mesh modify(const Mesh &mesh) override;

private:
  int _levels = 2;
  bool _round = true;
  float _crease = 180.0f;
};

// Fewer triangles.
class PH_API PhMeshDecimateComponent3d : public PhMeshModifierComponent3d {
public:
  float keep() const { return _keep; }
  void setKeep(float share);
  float error() const { return _error; }
  void setError(float metres);
  float crease() const { return _crease; }
  void setCrease(float degrees);

protected:
  Mesh modify(const Mesh &mesh) override;

private:
  float _keep = 0.5f;
  float _error = 0.0f;
  float _crease = 30.0f;
};

// Irons out noise, as a scan has it.
class PH_API PhMeshSmoothComponent3d : public PhMeshModifierComponent3d {
public:
  int times() const { return _times; }
  void setTimes(int times);
  float strength() const { return _strength; }
  void setStrength(float strength);
  bool keepsVolume() const { return _keepsVolume; }
  void setKeepsVolume(bool keep) { change(_keepsVolume, keep, "keepVolume"); }

protected:
  Mesh modify(const Mesh &mesh) override;

private:
  int _times = 5;
  float _strength = 0.5f;
  bool _keepsVolume = true;
};

// Which side of a mesh is lit.
enum class PhMeshFacing { Keep, Outward, Inward };

// How light falls on the mesh, anew from its triangles: smooth, with the edges
// that are hard, whatever its file or what came before says.
class PH_API PhMeshNormalsComponent3d : public PhMeshModifierComponent3d {
public:
  float crease() const { return _crease; }
  void setCrease(float degrees);
  PhMeshFacing facing() const { return _facing; }
  void setFacing(PhMeshFacing facing) { change(_facing, facing, "facing"); }

protected:
  Mesh modify(const Mesh &mesh) override;

private:
  float _crease = 40.0f;
  PhMeshFacing _facing = PhMeshFacing::Keep;
};

enum class PhMeshDeformKind { Twist, Bend, Taper };
enum class PhMeshDeformAxis { X, Y, Z };

// The whole shape about an axis through its node: turned along it, bent into an
// arc, or thinner towards an end.
class PH_API PhMeshDeformComponent3d : public PhMeshModifierComponent3d {
public:
  PhMeshDeformKind kind() const { return _kind; }
  void setKind(PhMeshDeformKind kind);
  PhMeshDeformAxis axis() const { return _axis; }
  void setAxis(PhMeshDeformAxis axis) { change(_axis, axis, "axis"); }
  float angle() const { return _angle; }
  void setAngle(float degrees) { change(_angle, degrees, "angle"); }
  float direction() const { return _direction; }
  void setDirection(float degrees) { change(_direction, degrees, "direction"); }
  float width() const { return _width; }
  void setWidth(float factor) { change(_width, factor, "width"); }
  float from() const { return _from; }
  void setFrom(float share);
  float to() const { return _to; }
  void setTo(float share);
  bool turns() const { return _kind != PhMeshDeformKind::Taper; }

protected:
  Mesh modify(const Mesh &mesh) override;

private:
  PhMeshDeformKind _kind = PhMeshDeformKind::Twist;
  PhMeshDeformAxis _axis = PhMeshDeformAxis::Y;
  float _angle = 90.0f;
  float _direction = 0.0f;
  float _width = 0.5f;
  float _from = 0.0f;
  float _to = 1.0f;
};

enum class PhMeshDisplaceSource { Noise, Picture };

// The surface in and out, by noise that can go on by itself or by how bright a
// picture is.
class PH_API PhMeshDisplaceComponent3d : public PhMeshModifierComponent3d {
public:
  PhMeshDisplaceComponent3d();
  ~PhMeshDisplaceComponent3d() override;

  PhMeshDisplaceSource source() const { return _source; }
  void setSource(PhMeshDisplaceSource source) {
    change(_source, source, "source");
  }
  float amount() const { return _amount; }
  void setAmount(float metres) { change(_amount, metres, "amount"); }
  float size() const { return _size; }
  void setSize(float metres);
  int detail() const { return _detail; }
  void setDetail(int layers);
  float speed() const { return _speed; }
  void setSpeed(float perSecond) { change(_speed, perSecond, "speed"); }
  int seed() const { return _seed; }
  void setSeed(int seed) { change(_seed, seed, "seed"); }
  PhRef<PhTextureResource> picture() const;
  void setPicture(PhRef<PhTextureResource> picture);
  float middle() const { return _middle; }
  void setMiddle(float level) { change(_middle, level, "middle"); }

  bool hasLiveContent() const override;

protected:
  Mesh modify(const Mesh &mesh) override;
  bool lookAround() override;

private:
  PhMeshDisplaceSource _source = PhMeshDisplaceSource::Noise;
  float _amount = 0.1f;
  float _size = 0.5f;
  int _detail = 2;
  float _speed = 0.0f;
  int _seed = 0;
  float _middle = 0.5f;
  PhRef<PhTextureResource> _picture;
  std::shared_ptr<const PhImage> _image;
  double _time = 0.0;
};

// Balls that flow into one another: one for each node right under this one,
// where it is, as large and as long as its scale makes it.
class PH_API PhMetaballsComponent3d : public PhMeshModifierComponent3d {
public:
  float radius() const { return _radius; }
  void setRadius(float metres);
  float reach() const { return _reach; }
  void setReach(float radii);
  float cell() const { return _cell; }
  void setCell(float metres);

protected:
  Mesh modify(const Mesh &mesh) override;
  bool lookAround() override;
  bool needsMesh() const override { return false; }

private:
  float _radius = 0.5f;
  float _reach = 1.0f;
  float _cell = 0.05f;
  std::vector<PhMatrix4f> _balls;
};
