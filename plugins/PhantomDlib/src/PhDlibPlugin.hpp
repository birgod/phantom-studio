#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// PhantomDlib: dlib's ways of finding faces, given to the engine's face server
// (PhProviderServer) -- detectors (HOG, CNN), landmarks (shape predictors) and
// a recogniser (the ResNet) -- and its model files (.dat) as assets.
class PhDlibPlugin : public PhPlugin, public PhObject {
private:
  bool _initialized = false;

public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhDlibPlugin)
