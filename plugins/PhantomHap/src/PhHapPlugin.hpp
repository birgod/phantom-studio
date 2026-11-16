#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// PhantomHap: HAP / HAP Alpha / HAP Q playback. Backends keep demuxing and
// audio; this plugin only turns HAP video packets into the GPU blocks they
// already contain.
//
// The plugin object has nothing to do: mapping the module registers PhHapCodec
// like any other reflected type, and PhVideoCodecs() finds it from there. What
// it does own is the snappy and hap dependencies, which stay inside this
// module -- Core knows only that some frames arrive block-compressed.
class PhHapPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override { return true; }
  void finalize() override {}
};
