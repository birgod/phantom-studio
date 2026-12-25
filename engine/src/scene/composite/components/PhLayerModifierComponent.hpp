#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <cstdint>
#include <optional>
#include <utility>

class PhScene;

// A component that does something to what the one it is beside draws. That one
// asks it, and only does its work again where the revision is another.
class PH_API PhLayerModifierComponent : public PhLayerComponent {
public:
  PhLayerModifierComponent() { touch(); }

  // Asked first: looks at what it reads besides its settings.
  virtual void lookAround() {}
  // Another number each time it would do something else, and for each of them.
  uint64_t revision() const { return _revision; }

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

// How far something has gone that goes on by itself in the time of its scene.
// Another speed does not change where it is.
class PH_API PhContentPace {
public:
  double gone() const { return _gone; }
  // Up to now; whether it is somewhere else than before.
  bool goOn(const PhScene *scene, float speed);
  // Back to where it began; whether it had gone anywhere.
  bool rewind();

private:
  double _gone = 0.0;
  std::optional<double> _last; // PhScene::contentTime
};