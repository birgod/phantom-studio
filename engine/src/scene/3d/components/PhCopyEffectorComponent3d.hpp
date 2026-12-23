#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhCopyEffector.hpp"
#include "render/PhMeshCopies.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <optional>
#include <vector>

// Moves, turns, sizes, colours, aims or hides the copies of a mesh
// (PhMeshCopiesComponent3d) that are near its node. Several work one after the
// other in document order, each on what the one before it left. The node's
// scale stretches the area and nothing else.
class PH_API PhCopyEffectorComponent3d : public PhComponent3d {
public:
  PhCopyEffectorComponent3d();
  ~PhCopyEffectorComponent3d() override;

  const PhCopyEffector &effector() const { return _effector; }
  template <typename T>
  void change(T PhCopyEffector::*member, const T &value, const char *property) {
    if (_effector.*member == value)
      return;
    _effector.*member = value;
    notifyPropertyChanged(property);
  }

  float radius() const { return _radius; }
  void setRadius(float radius);
  PhVector3f boxSize() const { return _boxSize; }
  void setBoxSize(const PhVector3f &size);
  // Bits: it works on the copies that share one of them
  // (PhMeshCopiesComponent3d::effectorMask).
  uint32_t group() const { return _group; }
  void setGroup(uint32_t group);

  // As it is at the scene's moment, in the world. Nothing where its node is
  // squashed flat or a number is none.
  std::optional<PhMeshCopies::Effector> placed() const;

  // Those that work on copies of `mask` in the tree `node` is in, the first
  // PhMeshCopies::MaxEffectors in document order.
  static std::vector<PhMeshCopies::Effector> reaching(const PhNode3d &node,
                                                      uint32_t mask);

  bool hasLiveContent() const override { return _effector.isMoving(); }
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

private:
  PhCopyEffector _effector;
  float _radius = 2.0f;
  PhVector3f _boxSize{4.0f, 4.0f, 4.0f};
  uint32_t _group = 1;
};
