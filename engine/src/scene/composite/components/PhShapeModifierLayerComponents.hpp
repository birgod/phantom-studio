#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhOutlines.hpp"
#include "core/PhPathEdits.hpp"
#include "core/PhVectorPath.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhShapeProvider2d.hpp"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

class PhLayer;

// Does something to the outline of the PhShapeLayerComponent it is beside
// before it is filled and drawn along, wherever among its fills and lines it is
// listed. Several are done in the order they are listed in, each to what the
// one before made of it. The shape keeps its own outline, asks them, and only
// where something changed.
class PH_API PhShapeModifierLayerComponent : public PhLayerComponent {
public:
  using Copy = PhShapeProvider2d::Copy;
  // The outline in pixels of its layer, from the lower left corner on, Y up.
  struct Content {
    PhVectorPath path;
    bool inside = true; // whether it has one: a line does not
    PhVector2f size;    // of the layer
  };

  PhShapeModifierLayerComponent() { touch(); }

  // Asked first: looks at what it reads besides its settings.
  virtual void lookAround() {}
  // Another number each time it would do something else, and for each of them.
  uint64_t revision() const { return _revision; }

  // Whether it is the outline that it changes, or how often that is drawn: then
  // it is asked for the copies, which are in pixels of the layer too.
  virtual bool isRepeating() const { return false; }
  virtual void modify(Content & /*content*/) {}
  virtual void repeat(std::vector<Copy> & /*copies*/,
                      const PhVector2f & /*size*/) const {}

protected:
  void touch();
  template <typename T> void change(T &held, T value, const char *property) {
    if (held == value)
      return;
    held = std::move(value);
    touch();
    notifyPropertyChanged(property);
  }
  // A number that is none is not taken.
  void change(float &held, float value, const char *property);
  void change(PhVector2f &held, const PhVector2f &value, const char *property);

private:
  uint64_t _revision = 0;
};

// Only a part of the outline.
class PH_API PhShapeTrimLayerComponent : public PhShapeModifierLayerComponent {
public:
  // 0 to 1 along it, either of them first.
  float start() const { return _start; }
  void setStart(float at) { change(_start, at, "start"); }
  float end() const { return _end; }
  void setEnd(float at) { change(_end, at, "end"); }
  // Both of them further on, 1 once around.
  float offset() const { return _offset; }
  void setOffset(float by) { change(_offset, by, "offset"); }
  // All outlines one after the other, and not each of them.
  bool asOne() const { return _asOne; }
  void setAsOne(bool one) { change(_asOne, one, "asOne"); }

  void modify(Content &content) override;

private:
  float _start = 0.0f, _end = 1.0f, _offset = 0.0f;
  bool _asOne = false;
};

class PH_API PhShapeRoundLayerComponent : public PhShapeModifierLayerComponent {
public:
  float radius() const { return _radius; }
  void setRadius(float pixels) { change(_radius, pixels, "radius"); }

  void modify(Content &content) override;

private:
  float _radius = 10.0f;
};

// A larger or a smaller one, as far out or in everywhere.
class PH_API PhShapeOffsetLayerComponent
    : public PhShapeModifierLayerComponent {
public:
  using Join = PhOutlines::Pen::Join;

  float amount() const { return _amount; }
  void setAmount(float pixels) { change(_amount, pixels, "amount"); }
  Join join() const { return _join; }
  void setJoin(Join join) { change(_join, join, "join"); }
  float miterLimit() const { return _miterLimit; }
  void setMiterLimit(float limit);

  void modify(Content &content) override;

private:
  float _amount = 10.0f;
  Join _join = Join::Miter;
  float _miterLimit = 4.0f;
};

// Has points along the outline move about.
class PH_API PhShapeWiggleLayerComponent
    : public PhShapeModifierLayerComponent {
public:
  float amount() const { return _amount; }
  void setAmount(float pixels);
  // From one point to the next.
  float spacing() const { return _spacing; }
  void setSpacing(float pixels);
  bool smooth() const { return _smooth; }
  void setSmooth(bool smooth) { change(_smooth, smooth, "smooth"); }
  // How many places a point goes to in a second.
  float speed() const { return _speed; }
  void setSpeed(float speed);
  // Added to where they are by then: 1 is the next place.
  float phase() const { return _phase; }
  void setPhase(float phase) { change(_phase, phase, "phase"); }
  int seed() const { return _seed; }
  void setSeed(int seed) { change(_seed, seed, "seed"); }

  bool hasLiveContent() const override { return _speed != 0.0f; }
  void onRewind() override;
  void lookAround() override;
  void modify(Content &content) override;

private:
  float _amount = 10.0f, _spacing = 50.0f, _speed = 1.0f, _phase = 0.0f;
  bool _smooth = true;
  int _seed = 0;
  double _gone = 0.0;
  std::optional<double> _lastStep; // PhScene::contentTime
};

// Draws all of the shape several times, each a step further on.
class PH_API PhShapeRepeaterLayerComponent
    : public PhShapeModifierLayerComponent {
public:
  static constexpr int kMostCopies = 1000;

  int copies() const { return _copies; }
  void setCopies(int count);
  // How many steps the first of them is from where the shape is.
  float offset() const { return _offset; }
  void setOffset(float steps) { change(_offset, steps, "offset"); }
  // One step: in pixels, degrees and times the size, about a place in the
  // layer's (0, 0)-(1, 1).
  const PhVector2f &move() const { return _move; }
  void setMove(const PhVector2f &pixels) { change(_move, pixels, "move"); }
  float rotation() const { return _rotation; }
  void setRotation(float degrees) { change(_rotation, degrees, "rotation"); }
  const PhVector2f &scale() const { return _scale; }
  void setScale(const PhVector2f &scale);
  const PhVector2f &anchor() const { return _anchor; }
  void setAnchor(const PhVector2f &at) { change(_anchor, at, "anchor"); }
  // Of the first and of the last.
  float startOpacity() const { return _startOpacity; }
  void setStartOpacity(float opacity);
  float endOpacity() const { return _endOpacity; }
  void setEndOpacity(float opacity);
  // Each of them under the one before, and not over it.
  bool under() const { return _under; }
  void setUnder(bool under) { change(_under, under, "under"); }

  bool isRepeating() const override { return true; }
  void repeat(std::vector<Copy> &copies, const PhVector2f &size) const override;

private:
  int _copies = 3;
  float _offset = 0.0f;
  PhVector2f _move{100.0f, 0.0f};
  float _rotation = 0.0f;
  PhVector2f _scale{1.0f, 1.0f};
  PhVector2f _anchor{0.5f, 0.5f};
  float _startOpacity = 1.0f, _endOpacity = 1.0f;
  bool _under = false;
};

// The shapes of the layers right under this one and this one's as one, which is
// filled and drawn along as this one is. Those under it are as they are made
// there, by their own modifiers, but for their colours.
class PH_API PhShapeMergeLayerComponent : public PhShapeModifierLayerComponent {
public:
  using Operation = PhPathEdits::Operation;

  PhShapeMergeLayerComponent();

  Operation operation() const { return _operation; }
  void setOperation(Operation operation) {
    change(_operation, operation, "operation");
  }
  bool showsParts() const { return _showsParts; }
  void setShowsParts(bool show) { change(_showsParts, show, "showParts"); }
  PhDiagnostic status() const { return _status.get(); }

  // Whether the shape of this layer is drawn as a part of one above it.
  static bool takes(const PhLayer &layer);

  void lookAround() override;
  void modify(Content &content) override;

private:
  struct Part {
    uint64_t revision = 0; // PhShapeLayerComponent::bringUpToDate
    const PhLayer *layer = nullptr;
    PhVectorTransform places; // to pixels of this layer
    bool operator==(const Part &) const = default;
  };
  void collect(const PhLayer &under, const PhVectorTransform &places,
               std::vector<Part> &parts) const;

  Operation _operation = Operation::Subtract;
  bool _showsParts = false;
  std::vector<Part> _parts;
  PhStatus _status;
};
