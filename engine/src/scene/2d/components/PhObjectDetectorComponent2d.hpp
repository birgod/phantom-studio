#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "cv/PhObjectDetection.hpp"
#include "reflection/PhApi.hpp"
#include "scene/2d/PhComponent2d.hpp"

#include <memory>
#include <string>
#include <vector>

class PhModelResource;

/**
 * @brief Finds things in what the camera on its node sees
 *
 * Asks the scene for its own camera's picture (a PhCameraFeed, drawn by the
 * scene's runtime like any other feed), reads it back on a worker thread and
 * runs a detector on it (PhObjectDetector: YOLOX's raw export or the RT-DETR
 * family's). What it finds is a property of the component, in the camera's
 * pixels -- what the camera's pixelToWorld turns into the world -- and the
 * editor draws it over the scene.
 *
 * Runs whether or not the scene plays: an environment is edited while it is
 * watched. Only a new picture is looked at again, and the scene is only drawn
 * again for an answer (hasLiveContent): a scene holding still costs nothing.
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
  float getMinScore() const;
  void setMinScore(float score);
  float getOverlap() const;
  void setOverlap(float overlap);
  // Class names to keep, comma-separated ("person, car"); empty keeps all.
  const std::string &getClasses() const;
  void setClasses(const std::string &classes);
  bool getShowBoxes() const;
  void setShowBoxes(bool show);

  // What was found in the last picture looked at, most certain first.
  std::vector<PhDetection> detections() const;
  int getCount() const;
  // "person 0.92, cup 0.61": the found, for a panel.
  std::string getSummary() const;
  PhDiagnostic getStatus() const;
  // How many pictures it has looked at: a test or a script waiting for the
  // next answer.
  int getFramesDetected() const;

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void onUnload() override;
  void drawGizmo(const PhGizmo2dContext &context) override;
};
