#pragma once

#include "core/PhDiagnostic.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhSplinePath3d.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <vector>

class PhNode3d;

// A point of the spline its node is right under: where the node is, as large
// as its scale makes it.
class PH_API PhSplinePointComponent3d : public PhComponent3d {
public:
  bool isCorner() const { return _corner; }
  void setCorner(bool corner);

  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

private:
  bool _corner = false;
};

// A line through the points under its node (PhSplinePointComponent3d), in their
// order, for others to go along (PhFollowSplineComponent3d), to stand on
// (PhMeshCopiesComponent3d) or to be drawn round (PhTubeComponent3d). It draws
// nothing itself but in the editor.
class PH_API PhSplineComponent3d : public PhComponent3d {
public:
  PhSplineComponent3d();
  ~PhSplineComponent3d() override;

  // The one on `node`, switched on; null without.
  static PhSplineComponent3d *on(const PhNode3d *node);

  bool isClosed() const { return _closed; }
  void setClosed(bool closed);
  bool isUpright() const { return _upright; }
  void setUpright(bool upright);

  // The nodes of its points, those switched off left out.
  std::vector<PhNode3d *> points() const;
  // Its points as they are now, taken by `to` from its node's space to another.
  PhSplineShape3d shape(const PhMatrix4f &to) const;
  // Through them, in the world; the same one until one of them moves. It may
  // not be valid.
  std::shared_ptr<const PhSplinePath3d> path() const;
  // Makes `path` the one of `shape` unless it is; true when it was another.
  static bool update(std::shared_ptr<const PhSplinePath3d> &path,
                     PhSplineShape3d shape);

  float length() const { return path()->length(); }
  PhDiagnostic status() const { return _status.get(); }

  void lateUpdateContent() override;
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

private:
  bool _closed = false;
  bool _upright = true;
  PhStatus _status;
  mutable std::shared_ptr<const PhSplinePath3d> _path;
};
