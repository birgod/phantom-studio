#pragma once

#include "core/PhRef.hpp"
#include "cv/PhObjectDetection.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>
#include <string>

class PhModelResource;

// The things in a picture, by an object detector (PhObjectDetection: YOLOX's
// raw export, the RT-DETR family's, or a bare DETR head as Hugging Face
// exports D-FINE and RF-DETR), for Track Detections to follow.
// `detections` is a tensor with a row for each, the most certain first: x, y,
// width, height (pixels), score, label (the class's index). Boxes that
// overlap more than `overlap` are one thing whatever class each says -- a
// DETR may give one car as both a car and a truck. `image` shows them.
//
// The classes are the model's: named on the model asset (Class Names), in a
// file beside it, or in its metadata, else COCO's 80 (PhClassNames). `names`
// gives them, comma-separated -- empty for COCO's -- for Count Crossings.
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
  // A second detector on the same looks, merged with the first's (an
  // ensemble: WBF is the merge for it). None by default.
  PhRef<PhModelResource> getExtraModel() const;
  void setExtraModel(PhRef<PhModelResource> model);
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
  // How the picture is fitted to the model (PhDetectorResize), and how what
  // is found comes together (PhDetectionMerge, PhDetectionPlan).
  PhDetectorResize getResize() const;
  void setResize(PhDetectorResize resize);
  PhDetectionMerge getMerge() const;
  void setMerge(PhDetectionMerge merge);
  float getSoftSigma() const;
  void setSoftSigma(float sigma);
  bool getFlip() const;
  void setFlip(bool flip);
  PhVector2f getFocusMin() const;
  void setFocusMin(PhVector2f corner);
  PhVector2f getFocusMax() const;
  void setFocusMax(PhVector2f corner);
  bool getFocusOnly() const;
  void setFocusOnly(bool only);

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onAsyncReset() override;
};
