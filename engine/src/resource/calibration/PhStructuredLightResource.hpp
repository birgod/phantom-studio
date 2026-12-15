#pragma once

#include "calibration/PhGrayCode.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "resource/procedure/PhProcedureResource.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhImage;
class PhTestPatternResource;

// What a warp fitted to a scan makes the picture right from.
//   CameraView  where the camera was: the picture fills a part of what it saw
//   ModelUv     everywhere: the picture lies on the model by its texture
//               coordinates (Bake Scan To UV first)
enum class PhWarpScanFit : uint8_t { CameraView, ModelUv };

// Finding out which projector pixel each camera pixel sees, by showing it: the
// Test Pattern goes through its Gray code on the projector and the camera is
// read after each. Point the camera at what is lit, show the Test Pattern
// through the projector's output, and scan. It takes as long as the sequence is
// (about 40 pictures, each waiting for the projector and the camera to catch
// up), and nothing may move in that time.
//
// Fix the camera's exposure first: a camera that adjusts itself between a
// picture and its inverse reads them as something else.
//
// The answer is what a Projector Calibrator takes for a view of its surface
// (scanView), and what a warp fits itself to (PhFitWarpToScanCommand).
//
// Other Cameras watch the same scan and each read what they see: two cameras
// that saw the same projector pixel saw the same place, which relates them
// with no board (a Camera Pair Calibrator). Every step waits for the slowest.
class PH_API PhStructuredLightResource : public PhProcedureResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhStructuredLightResource();
  ~PhStructuredLightResource() override;

  std::vector<PhProcedureStep> getSteps() const override;

  PhRef<PhSensorSourceResource> getCamera() const;
  void setCamera(PhRef<PhSensorSourceResource> camera);
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;
  // More cameras that watch the same scan; each reads what it sees.
  std::vector<std::shared_ptr<PhSensorSourceResource>> getOtherCameras() const;
  void setOtherCameras(
      const std::vector<std::shared_ptr<PhSensorSourceResource>> &cameras);
  PhRef<PhTestPatternResource> getPattern() const;
  void setPattern(PhRef<PhTestPatternResource> pattern);

  // Seconds to wait after changing the picture, for it to have left the
  // projector and reached the camera. Zero measures it at the start of a scan.
  float getSettle() const;
  void setSettle(float seconds);
  // What was measured last.
  float getMeasuredSettle() const;
  // Pictures averaged for each step, against the camera's grain.
  int getFramesPerStep() const;
  void setFramesPerStep(int frames);
  float getMinContrast() const;
  void setMinContrast(float levels);
  int getWindow() const;
  void setWindow(int pixels);
  int getSampleSpacing() const;
  void setSampleSpacing(int pixels);
  // Shows what was found rather than the camera's picture.
  bool getShowMap() const;
  void setShowMap(bool show);

  // On its own thread: the status says when it is done, and `done`, if given,
  // is called there with whether it worked, before isScanning() turns false.
  // False if one is already running.
  bool scan(std::function<void(bool)> done = {});
  void startScan() { scan(); }
  // The same, here. True when it worked.
  bool scanAndWait();
  void cancelScan();
  bool isScanning() const;
  float getProgress() const; // 0 to 1

  // The last scan whole, while this asset has been open since. Null after it
  // is opened again: what is kept with the project is getSamples().
  std::shared_ptr<const PhGrayCodeMap> getMap() const;
  // The camera's picture with the projector showing white: what is lit, as it
  // was during the last scan. Null as for getMap().
  std::shared_ptr<const PhImage> getWhiteFrame() const;
  PhProjectionSamples getSamples() const;
  void setSamples(const PhProjectionSamples &samples);
  // What each of the other cameras read in the same scan, in their order.
  // Invalid for one that read nothing.
  std::vector<PhProjectionSamples> getOtherSamples() const;
  void setOtherSamples(const std::vector<PhProjectionSamples> &samples);
  // The camera's (0) or another's (1 on): invalid if there is none.
  PhProjectionSamples getSamplesOf(int camera) const;
  // What of the scan fell on a model's surface: u, v of its texture and u, v of
  // the projector, for each place. Baked by the projector's Bake Scan To UV.
  std::vector<float> getSurfacePoints() const;
  void setSurfacePoints(const std::vector<float> &points);
  void clearScan();

  // Where the scan is used. The node standing where the camera stood in the
  // scene that models the room, by id (a Camera, or a Panoramic Camera for a
  // 360 degree one): Place From Scan and Bake Scan To UV trace rays from it.
  // Set by its step's command (PhSetScanCameraCommand).
  std::string getScanCamera() const;
  void setScanCamera(const std::string &nodeId);
  // Place From Scan works out the lens too, rather than taking the
  // projector's. Needs a model with depth: on one flat wall a lens cannot be
  // told from a distance.
  bool getScanSolvesLens() const;
  void setScanSolvesLens(bool solves);
  // How Fit Warp To Scan fits a warp, and which part of the camera's picture
  // (x, y, width, height in its pixels; empty, all the scan found) the warped
  // picture fills.
  PhWarpScanFit getWarpFit() const;
  void setWarpFit(PhWarpScanFit fit);
  PhVector4f getWarpRegion() const;
  void setWarpRegion(const PhVector4f &region);

  // Scans that have worked since this was opened.
  uint64_t getScanCount() const;

protected:
  void onEnable() override;
  void onDisable() override;
};
