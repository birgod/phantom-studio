#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// PhantomNDI: send a canvas -- picture and one audio bus -- onto the network.
//
// The plugin registers an output target type, which is all it takes to appear
// wherever outputs are chosen. Everything else about an output (which canvas,
// how it is cropped and placed, which mix it carries) is the engine's, so this
// module holds nothing but the SDK.
class PhNdiPlugin : public PhPlugin, public PhObject {
public:
  // ⚠️ Runs at plugin.instance.reset(), which PhPluginServer does immediately
  // before unmapping the module -- later than finalize(), and later than every
  // subsystem's teardown. That is the only point at which no NDI object is
  // left, and the SDK has to be closed there: its discovery keeps a thread of
  // its own, and a thread outliving the code it runs is a SIGSEGV at exit.
  ~PhNdiPlugin() override;

  bool initialize() override;
  void finalize() override;
};
