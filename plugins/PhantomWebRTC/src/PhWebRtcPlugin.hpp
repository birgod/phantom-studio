#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// PhantomWebRTC: canvases out to browsers (WHEP), streams in from browsers and
// OBS (WHIP). The output and input are reflected resource types; this module
// holds libdatachannel's process-wide state.
class PhWebRtcPlugin : public PhPlugin, public PhObject {
public:
  // ⚠️ Runs at plugin.instance.reset(), immediately before the module is
  // unmapped: libdatachannel's thread pool and its ICE/SCTP threads run this
  // module's code, so they are stopped here, once every connection is gone.
  ~PhWebRtcPlugin() override;

  bool initialize() override;
  void finalize() override;
};
