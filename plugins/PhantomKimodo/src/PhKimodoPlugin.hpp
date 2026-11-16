#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// PhantomKimodo: text to motion with NVIDIA's Kimodo, run here on GGML (CPU or
// Vulkan) through kimodo.cpp. Brings the Generate Motion node and the Kimodo
// settings; the model is loaded by the first generation, not at startup.
class PhKimodoPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhKimodoPlugin)
