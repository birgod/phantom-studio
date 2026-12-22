#pragma once

#include <plugin/PhPlugin.hpp>

// PhantomStreaming: canvases encoded and served over streaming protocols --
// low-latency HLS, RTSP and RTMP out (to YouTube/Twitch or any server) -- or
// recorded to a movie file, and RTMP in (from OBS). Everything is a reflected
// type; the module holds nothing of its own beyond the live outputs and inputs.
class PhStreamingPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};
