#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>
#include <memory>

// PhantomHap: HAP / HAP Alpha / HAP Q playback, registered as a custom video
// decoder with libavbridge. Backends keep demuxing and audio; this plugin only
// turns HAP video packets into the GPU blocks they already contain.
//
// The snappy and hap dependencies stay inside this plugin -- Core knows only
// that some frames arrive block-compressed.
class PhHapPlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhHapPlugin();
  ~PhHapPlugin() override;

  PhHapPlugin(const PhHapPlugin &) = delete;
  PhHapPlugin &operator=(const PhHapPlugin &) = delete;
  PhHapPlugin(PhHapPlugin &&) = delete;
  PhHapPlugin &operator=(PhHapPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhHapPlugin)
