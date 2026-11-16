#pragma once

#include <output/PhOutputTarget.hpp>

#include <memory>
#include <string>

// One Syphon server: the composited picture, shared with other applications on
// this computer without leaving the GPU.
//
// The layers are composited straight into the server's IOSurface (see
// PhSyphonSurface), and the server tells its clients once that has run. One GPU
// pass per frame, no copy and no read-back.
//
// Self-synchronized: the server is told only once the GPU has drawn the frame,
// and that wait happens after the render lock is let go rather than holding up
// every scene behind it.
class PhSyphonOutputTarget : public PhOutputTarget {
public:
  PhSyphonOutputTarget(const std::string &serverName, int width, int height);
  ~PhSyphonOutputTarget() override;

  PhOutputTargetCaps caps() const override;
  bool open() override;
  void close() override;
  void present(PhOutputCompositor &compositor,
               const std::vector<PhOutputFeed> &layers) override;
  std::string describe() const override;

  // Whether a server can be created here at all (see PhSyphonSurface).
  static bool available();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
