#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

class PhModelResource;

// The things in a picture, by an object detector (PhObjectDetection: YOLOX's
// raw export, the RT-DETR family's, or a bare DETR head as Hugging Face
// exports D-FINE and RF-DETR), for Track Detections to follow.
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
  // For a DETR exported with its picture's size left free: the square it is
  // given (0: 640). RF-DETR-S wants 512, -M 576.
  int getInputSize() const;
  void setInputSize(int size);
  // For a bare DETR head whose graph does not normalise the picture itself.
  bool getImageNetValues() const;
  void setImageNetValues(bool imageNet);

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onAsyncReset() override;
};
