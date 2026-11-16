#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <string>

class PH_API PhGraphTriggerState {
private:
  std::string _lastValue;
  bool _observed = false;

public:
  void reset() {
    _lastValue.clear();
    _observed = false;
  }

  bool detect(const PhVariant &value) {
    if (!value.isValid()) {
      return false;
    }

    const std::string current = value.toString();
    if (_observed && current == _lastValue) {
      return false;
    }

    const bool fire = _observed || !current.empty();
    _lastValue = current;
    _observed = true;
    return fire;
  }

  bool observed() const { return _observed; }

  bool changed(const PhVariant &value) const {
    return value.isValid() && _observed && value.toString() != _lastValue;
  }

  void observe(const PhVariant &value) {
    if (!value.isValid()) {
      return;
    }
    _lastValue = value.toString();
    _observed = true;
  }
};
