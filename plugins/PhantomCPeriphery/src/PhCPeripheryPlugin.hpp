#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

// Support plugin: it offers no device itself. It exists to house the shared
// c-periphery backend (PhCPeripheryHeaderResource + the vendored c-periphery),
// which the board plugins (PhantomRaspberryPi, PhantomJetson) link against so
// the device implementation is compiled once. Being a valid plugin lets the
// engine's loader accept the .so; initialize()/finalize() are no-ops.
class PhCPeripheryPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhCPeripheryPlugin)
