#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "cv/PhObjectDetection.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/2d/PhComponent2d.hpp"

#include <memory>
#include <string>
#include <vector>

class PhImage;
class PhModelResource;

/**
 * @brief Finds things in a picture on its node
 *
 * The picture is a sprite's on this node -- a camera's live picture, a movie,
 * through a Media Texture -- read as it is, at its own pixels; or, with no
 * sprite, what the camera on this node sees (a PhCameraFeed, drawn by the
 * scene's runtime like any other feed). It is looked at on a worker thread by
 * a detector (PhObjectDetector: YOLOX's raw export, the RT-DETR family's, a
 * bare DETR head), with a second model, the mirror and a part looked at again
 * merged in when asked (phDetect). What it finds is in the picture's pixels,
 * which pixelToWorld puts in the world, and the editor draws it over the
 * scene.
 *
 * Runs whether or not the scene plays: an environment is edited while it is
 * watched. Only a new picture is looked at again.
 */
class PH_API PhObjectDetectorComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhObjectDetectorComponent2d();
  ~PhObjectDetectorComponent2d() override;

  PhRef<PhModelResource> getModel() const;
  void setModel(PhRef<PhModelResource> model);
  PhRef<PhModelResource> getExtraModel() const;
  void setExtraModel(PhRef<PhModelResource> model);
  float getMinScore() const;
  void setMinScore(float score);
  float getOverlap() const;
  void setOverlap(float overlap);
  // Class names to keep, comma-separated ("person, car"); empty keeps all.
  const std::string &getClasses() const;
  void setClasses(const std::string &classes);
  int getInputSize() const;
  void setInputSize(int size);
  bool getImageNetValues() const;
  void setImageNetValues(bool imageNet);
  PhDetectorResize getResize() const;
  void setResize(PhDetectorResize resize);
  PhDetectionMerge getMerge() const;
  void setMerge(PhDetectionMerge merge);
  float getSoftSigma() const;
  void setSoftSigma(float sigma);
  bool getFlip() const;
  void setFlip(bool flip);
  // A part looked at again on its own: corners as fractions of the picture
  // (from its top-left); the same for none.
  PhVector2f getFocusMin() const;
  void setFocusMin(PhVector2f corner);
  PhVector2f getFocusMax() const;
  void setFocusMax(PhVector2f corner);
  bool getFocusOnly() const;
  void setFocusOnly(bool only);
  bool getShowBoxes() const;
  void setShowBoxes(bool show);
  // Each box's class and score over it ("car 0.82").
  bool getShowLabels() const;
  void setShowLabels(bool show);

  // What was found in the last picture looked at, most certain first, in its
  // pixels.
  std::vector<PhDetection> detections() const;
  // The picture itself (RGB8 or RGBA8), as it was looked at: what a view of
  // what was found is drawn on.
  std::shared_ptr<const PhImage> picture() const;
  // That picture's size, and when it was taken (seconds, steady clock): what
  // a tracker steps by.
  PhVector2i pictureSize() const;
  double pictureTime() const;
  int getCount() const;
  // "person 0.92, cup 0.61": the found, for a panel.
  std::string getSummary() const;
  // The names of the model's classes, by the labels it gives
  // (PhClassNames); empty for COCO's. Those of the last answer.
  const std::vector<std::string> &classNames() const;
  std::string getClassesInfo() const;
  PhDiagnostic getStatus() const;
  // How many pictures it has looked at: a tracker, a test or a script
  // waiting for the next answer.
  int getFramesDetected() const;

  // Between the picture's pixels and the world: through the sprite on this
  // node, or the camera.
  PhVector2f pixelToWorld(const PhVector2f &pixel) const;
  PhVector2f worldToPixel(const PhVector2f &world) const;
  // How long one of the picture's pixels is in world units, near `pixel`.
  float worldPerPixel(const PhVector2f &pixel) const;

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void onUnload() override;
  void drawGizmo(const PhGizmo2dContext &context) override;
};
