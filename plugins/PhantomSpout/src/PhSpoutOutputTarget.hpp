#pragma once

#include <output/PhOutputTarget.hpp>

#include <memory>
#include <string>

// One Spout sender: the composited picture, shared with other applications on
// this computer without leaving the GPU.
//
// The layers are composited straight into a bridge texture (PhSpoutBridge),
// which SpoutDX then copies into the texture receivers open. Two GPU passes per
// frame and no read-back: where NDI reads every frame back to send it, this
// never touches the pixels on the CPU.
class PhSpoutOutputTarget : public PhOutputTarget {
public:
  PhSpoutOutputTarget(const std::string &senderName, int width, int height);
  ~PhSpoutOutputTarget() override;

  PhOutputTargetCaps caps() const override;
  bool open() override;
  void close() override;
  void present(PhOutputCompositor &compositor,
               const std::vector<PhOutputFeed> &layers) override;
  std::string describe() const override;

  // Whether a sender can be created here at all (see PhSpoutD3D11).
  static bool available();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
