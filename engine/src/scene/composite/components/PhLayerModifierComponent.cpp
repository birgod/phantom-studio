#include "scene/composite/components/PhLayerModifierComponent.hpp"

#include "scene/PhScene.hpp"

#include <atomic>
#include <cmath>

void PhLayerModifierComponent::touch() {
  static std::atomic<uint64_t> last{0};
  _revision = ++last;
}
void PhLayerModifierComponent::change(float &held, float value,
                                      const char *property) {
  if (std::isfinite(value))
    change<float>(held, value, property);
}
void PhLayerModifierComponent::change(PhVector2f &held, const PhVector2f &value,
                                      const char *property) {
  if (std::isfinite(value.x()) && std::isfinite(value.y()))
    change<PhVector2f>(held, value, property);
}

bool PhContentPace::goOn(const PhScene *scene, float speed) {
  if (speed == 0.0f || !scene) {
    _last.reset();
    return false;
  }
  const double now = scene->contentTime();
  const double by = _last ? (now - *_last) * speed : 0.0;
  _last = now;
  _gone += by;
  return by != 0.0;
}
bool PhContentPace::rewind() {
  _last.reset();
  return std::exchange(_gone, 0.0) != 0.0;
}