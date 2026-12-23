#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <memory>

enum class PhLayoutDirection { Row, Column, Grid };

// Where a layer sits across the direction the others follow it in.
enum class PhLayoutAlign { Start, Center, End, Stretch };

// What is done with room that no layer takes.
enum class PhLayoutPack { Start, Center, End, SpaceBetween };

/**
 * @brief Places its layer's children in a row, a column or a grid
 *
 * In the order of the outliner, from the top-left, as large as the layer. A
 * child that is not shown takes no room. With `fill` they share the room there
 * is; otherwise each is its own size.
 *
 * What it decides is laid over a child's own position and size
 * (PhLayer::setPlacement), which stay as they are and are what is saved: taken
 * out of the layout, a child is where it was. A child's rotation and scale are
 * on top of its place, about its pivot, and take no part.
 *
 * Layouts nest: a row in a column is a panel.
 */
class PH_API PhLayoutLayerComponent : public PhLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLayoutLayerComponent();
  ~PhLayoutLayerComponent() override;

  PhLayoutLayerComponent(const PhLayoutLayerComponent &) = delete;
  PhLayoutLayerComponent &operator=(const PhLayoutLayerComponent &) = delete;

  void setDirection(PhLayoutDirection direction);
  PhLayoutDirection direction() const;
  // Of a grid; 0 for as many as make it about as wide as it is high.
  void setColumns(int columns);
  int columns() const;
  // Between one and the next, across and down.
  void setSpacing(const PhVector2f &spacing);
  const PhVector2f &spacing() const;
  // Around them all, at the sides and at the top and bottom.
  void setPadding(const PhVector2f &padding);
  const PhVector2f &padding() const;
  void setFill(bool fill);
  bool fill() const;
  void setAlign(PhLayoutAlign align);
  PhLayoutAlign align() const;
  void setPack(PhLayoutPack pack);
  PhLayoutPack pack() const;

  // It is laid out over the whole of what it is put on.
  PhVector2f preferredLayerSize() const override;

  // While something moved since it last placed them.
  bool hasLiveContent() const override;
  // Before its children's: a control draws itself in the size it has.
  void onUpdateContent() override;

protected:
  void onOwnerChanged() override;
  void onEnabledChanged(bool enabled) override;
};

/**
 * @brief What a layout does with this one layer
 *
 * Only for one that is to be treated apart from the others; a layout knows what
 * to do without it.
 */
class PH_API PhLayoutItemLayerComponent : public PhLayerComponent {
private:
  float _share = 1.0f;
  bool _leftOut = false;

public:
  // How much of the room there is: 2 is twice what 1 is. 0 is its own size.
  void setShare(float share);
  float share() const { return _share; }
  // Not placed, and no room kept: a background.
  void setLeftOut(bool leftOut);
  bool leftOut() const { return _leftOut; }
};
