#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

class PhModelResource;

// The things in a picture, by an object detector (PhObjectDetection: YOLOX's
// raw export or the RT-DETR family's), for Track Detections to follow.
// `detections` is a tensor with a row for each, the most certain first: x, y,
// width, height (pixels), score, label (the COCO class's index). Boxes that
// overlap more than `overlap` are one thing whatever class each says -- a
// DETR may give one car as both a car and a truck. `image` shows them.
//
// Keep the minimum score low (0.1) when a tracker follows: ByteTrack and its
// kin carry a track on through the unsure detections.
class PH_API PhDetectObjectsNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhDetectObjectsNode();
  ~PhDetectObjectsNode() override;

  PhRef<PhModelResource> getModel() const;
  void setModel(PhRef<PhModelResource> model);
  float getMinScore() const;
  void setMinScore(float score);
  float getOverlap() const;
  void setOverlap(float overlap);
  // Class names to keep, comma-separated ("car, truck"); empty keeps all.
  const std::string &getClasses() const;
  void setClasses(const std::string &classes);

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onAsyncReset() override;
};
