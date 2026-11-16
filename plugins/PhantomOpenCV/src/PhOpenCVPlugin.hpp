#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

// PhantomOpenCV: brings OpenCV image processing into the node graph. Provides
// graph nodes (blur, edge detection, threshold, ...) that consume and produce
// the engine's shared CPU image (PhImage) via a cv::Mat adapter.
class PhOpenCVPlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOpenCVPlugin();
  ~PhOpenCVPlugin() override;

  PhOpenCVPlugin(const PhOpenCVPlugin &) = delete;
  PhOpenCVPlugin &operator=(const PhOpenCVPlugin &) = delete;
  PhOpenCVPlugin(PhOpenCVPlugin &&) = delete;
  PhOpenCVPlugin &operator=(PhOpenCVPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

// Register plugin for dynamic loading
PH_REGISTER_PLUGIN(PhOpenCVPlugin)
