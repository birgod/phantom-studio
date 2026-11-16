#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

class PhAudioClipResource;

// Source node: emits the PCM of a referenced audio clip resource onto the graph
// as one PhAudioBuffer (the whole clip), so a clip added to the project can be
// analyzed / processed by audio nodes. Pure data reference — playback of a clip
// lives in PhAudioPlayer (component); this only extracts the samples.
class PH_API PhAudioClipNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioClipNode();
  ~PhAudioClipNode() override;

  PhRef<PhAudioClipResource> clip() const;
  void setClip(PhRef<PhAudioClipResource> clip);

  void process() override;

protected:
};
