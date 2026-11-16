#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// PhantomDeckLink: send a canvas out of Blackmagic SDI / HDMI hardware.
//
// Like every output plugin this registers a target type and nothing else. What
// it owns is the SDK, and the fact that the driver it talks to is installed on
// the machine rather than shipped with the application.
class PhDeckLinkPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};
