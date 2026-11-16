#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Encodes the input image to Base64 for vision APIs (Claude/OpenAI). Outputs
// the raw base64, its media type, and a ready-to-use data URI. Re-encodes only
// when the image or format changes.
class PH_API PhImageToBase64Node : public PhGraphNode {
public:
  enum class Format { Png, Jpeg };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageToBase64Node();
  ~PhImageToBase64Node() override;

  Format format() const;
  void setFormat(Format format);

  void process() override;
};
