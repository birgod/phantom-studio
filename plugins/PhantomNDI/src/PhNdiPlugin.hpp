#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>

// PhantomNDI: send a canvas -- picture and one audio bus -- onto the network.
//
// The plugin registers an output target type, which is all it takes to appear
// wherever outputs are chosen. Everything else about an output (which canvas,
// how it is cropped and placed, which mix it carries) is the engine's, so this
// module holds nothing but the SDK.
class PhNdiPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};
