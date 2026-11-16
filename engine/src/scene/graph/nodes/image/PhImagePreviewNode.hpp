#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

class PhImage;

// Sink node: receives a shared CPU image on its "image" input and holds the
// latest frame so the editor can show a thumbnail. Exposes readonly geometry
// for the inspector.
class PH_API PhImagePreviewNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImagePreviewNode();
  ~PhImagePreviewNode() override;

  // Latest received image (null until an image flows in).
  std::shared_ptr<PhImage> image() const;

  int imageWidth() const;
  int imageHeight() const;
  bool hasImage() const;

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
