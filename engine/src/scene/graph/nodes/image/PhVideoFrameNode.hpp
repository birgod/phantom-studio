#pragma once

#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

class PhResource;

// Source node: the picture of a movie or of a device (a webcam, a stream, a
// capture card, a processor's picture) as a CPU image, with playing / position.
// Reads through PhMediaPlayback, as a Media Player does, so it takes the same
// sources. A movie's playhead is its own and the graph drives it; a live input
// has no playhead, and the transport ports do nothing for it.
class PH_API PhVideoFrameNode : public PhGraphNode, public PhTransportProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVideoFrameNode();
  ~PhVideoFrameNode() override;

  PhRef<PhResource> source() const;
  void setSource(PhRef<PhResource> source);
  // Which of a device's sensors, when the device is read through its sensors;
  // empty, the first with a picture.
  const std::string &sensor() const;
  void setSensor(const std::string &name);
  std::string getSourceChoices() const;
  std::string getSensorChoices() const;
  bool hasDeviceSource() const;

  bool playOnStart() const;
  void setPlayOnStart(bool playOnStart);

  void process() override;

  // The movie's playhead, so a Transport node or a timeline can drive it. Null
  // for a live input.
  PhTransport *transport() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
};
