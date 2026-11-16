#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// DSLR and mirrorless cameras through libgphoto2 (PhGPhoto2CameraResource).
class PhGPhoto2Plugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhGPhoto2Plugin)
