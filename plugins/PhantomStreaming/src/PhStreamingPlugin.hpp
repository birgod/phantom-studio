#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// PhantomStreaming: canvases served over streaming protocols -- low-latency
// HLS, RTSP and RTMP out (to YouTube/Twitch or any server), and RTMP in (from
// OBS). Everything is a reflected type; the module holds nothing of its own
// beyond the live outputs and inputs.
class PhStreamingPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};
