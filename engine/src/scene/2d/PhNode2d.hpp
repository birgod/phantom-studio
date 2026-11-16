#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhSceneNode.hpp"

#include <memory>
#include <string>
#include <string_view>

class PhComponent2d;

/**
 * @brief A node of a 2D scene
 *
 * A position, a rotation and a scale in world units, y up, on top of the tree
 * and components every node has (PhSceneNode). How big a thing is belongs to
 * what draws it (a sprite's picture), not to the node.
 */
class PH_API PhNode2d : public PhSceneNodeOf<PhNode2d, PhComponent2d> {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  bool acceptsComponent(const PhNodeComponent &component) const override;
  bool acceptsChild(const PhSceneNode &child) const override;
  std::unique_ptr<PhSceneNode> makeNode(const std::string &name) const override;

protected:
  std::shared_ptr<PhNodeComponent>
  makeComponent(const std::string &typeName) const override;
  bool coversTransformProperty(std::string_view name) const override {
    return isTransformProperty(name);
  }

public:
  PhNode2d();
  explicit PhNode2d(const std::string &name);
  ~PhNode2d() override;

  const PhVector2f &position() const;
  void setPosition(const PhVector2f &position);
  // Degrees, counter-clockwise.
  float rotation() const;
  void setRotation(float degrees);
  const PhVector2f &scale() const;
  void setScale(const PhVector2f &scale);

  // Parent's frame <- this node's.
  PhMatrix4f getLocalMatrix() const;
  // World <- this node's.
  PhMatrix4f getWorldMatrix() const;
  PhVector2f worldPosition() const;
  // A world point in this node's own frame.
  PhVector2f worldToLocal(const PhVector2f &world) const;

  PhNode2d *createChild(const std::string &name = "Node");

  // The properties the transform lock covers.
  static bool isTransformProperty(std::string_view name);
};
