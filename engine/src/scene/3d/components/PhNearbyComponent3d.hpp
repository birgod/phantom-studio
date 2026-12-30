#pragma once

#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>
#include <vector>

class PhNode3d;

// What is near its node, as PhScene3d::nodesNear finds it: how many things are
// within `radius` of its origin, which is the nearest and how far off it is.
// Its own node, what is under it and what it is a part of are left out.
//
// Looked at as each step ends, when all have moved. What comes within the
// radius adds to `entered` and is named by `lastEntered`, what goes to `left`
// and `lastLeft`, as a graph reading them (Get Property) goes by: they begin
// anew as the scene starts, with what is there coming in.
class PH_API PhNearbyComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhNearbyComponent3d();
  ~PhNearbyComponent3d() override;

  PhNearbyComponent3d(const PhNearbyComponent3d &) = delete;
  PhNearbyComponent3d &operator=(const PhNearbyComponent3d &) = delete;

  // Metres in the world, whatever the node's scale.
  float radius() const;
  void setRadius(float metres);
  // Only what has this tag; empty: all.
  const std::string &tag() const;
  void setTag(const std::string &tag);

  int count() const;
  // By name; empty when there is none.
  const std::string &nearest() const;
  // Metres; the radius when there is none.
  float nearestDistance() const;
  int entered() const;
  const std::string &lastEntered() const;
  int left() const;
  const std::string &lastLeft() const;

  // Those that are there now, nearest first.
  std::vector<PhNode3d *> nodes() const;

  bool drawsInPass(PhRender3dPass pass) const override { return false; }
  void lateUpdateContent() override;
  // How far it looks, when it is selected.
  void renderGizmo(const PhEditorDrawContext &context) override;

protected:
  void onStart() override;
};