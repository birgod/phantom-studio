#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>
#include <string>

class PhModelResource;

// What each pixel of a picture is (PhSegmentation: an instance model such as
// Mask R-CNN, or a semantic one such as LRASPP or SegFormer). `segments` is a
// tensor with a row for each, the surest first, as Detect Objects gives them
// (x, y, width, height around its pixels, score, label), so Track Objects and
// Track Detections take it. `labels` is each pixel's class + 1 (R8, 0 for
// none), `mask` white where any segment is, `image` the picture with them
// painted on.
class PH_API PhSegmentNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSegmentNode();
  ~PhSegmentNode() override;

  PhRef<PhModelResource> getModel() const;
  void setModel(PhRef<PhModelResource> model);
  float getMinScore() const;
  void setMinScore(float score);
  int getMinPixels() const;
  void setMinPixels(int pixels);
  // Class names to keep, comma-separated; empty keeps all.
  const std::string &getClasses() const;
  void setClasses(const std::string &classes);
  // A semantic model with its size left free: the picture's longer side (0:
  // 640).
  int getInputSize() const;
  void setInputSize(int size);

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onAsyncReset() override;
};
