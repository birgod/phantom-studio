#pragma once

#include <plugin/PhPlugin.hpp>

// PhantomOpenColorIO: colour management by an OpenColorIO configuration. Brings
// a colour transform provider (what a View Transform component shows a scene
// through) and, just by its module being mapped, a codec for lookup table
// files.
class PhOpenColorIOPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};
