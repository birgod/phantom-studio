#pragma once

#include "calibration/PhProjectorColor.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhColorLut.hpp"
#include "resource/procedure/PhProcedureResource.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhTestPatternResource;

// A projector's colour, measured through a camera, and the table that puts it
// right. Show the Test Pattern through the projector's output, point the camera
// at where it lands, fix the camera's exposure and white balance, and Measure:
// it goes through black, white, each channel alone and a lattice of colours
// (about fifty pictures), and averages what the camera sees where the
// projector lights.
//
// Bake LUT then writes the table a Color Adjust puts before the projector: its
// grey made even and its curve made `targetGamma`, so a picture made for a
// display looks as it should. With others in Match With, measured by the same
// camera, all of them are baked to one white -- the brightest each can make --
// and, with Match Black, one black: projectors side by side, or blended,
// stop looking different.
class PH_API PhProjectorColorCalibratorResource : public PhProcedureResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhProjectorColorCalibratorResource();
  ~PhProjectorColorCalibratorResource() override;

  std::vector<PhProcedureStep> getSteps() const override;

  PhRef<PhSensorSourceResource> getCamera() const;
  void setCamera(PhRef<PhSensorSourceResource> camera);
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;
  PhRef<PhTestPatternResource> getPattern() const;
  void setPattern(PhRef<PhTestPatternResource> pattern);

  // Seconds to wait after each colour; zero measures it at the start.
  float getSettle() const;
  void setSettle(float seconds);
  float getMeasuredSettle() const;
  int getFramesPerStep() const;
  void setFramesPerStep(int frames);
  // Levels white has to be above black for a camera pixel to be measured.
  float getMinContrast() const;
  void setMinContrast(float levels);
  // Steps of each channel's ramp, and of each side of the lattice.
  int getRampLevels() const;
  void setRampLevels(int levels);
  int getGridLevels() const;
  void setGridLevels(int levels);
  // The camera's own curve, undone before anything is measured: 1 for a
  // camera that reads light linearly, about 2.2 for one that sends video.
  float getCameraGamma() const;
  void setCameraGamma(float gamma);

  // The curve a picture is made for.
  float getTargetGamma() const;
  void setTargetGamma(float gamma);
  // Projectors to agree with, each measured by this camera.
  std::vector<std::shared_ptr<PhProjectorColorCalibratorResource>>
  getMatchWith() const;
  void setMatchWith(
      const std::vector<std::shared_ptr<PhProjectorColorCalibratorResource>>
          &others);
  bool getMatchBlack() const;
  void setMatchBlack(bool match);
  int getLutSize() const;
  void setLutSize(int size);
  // Where the table is written. Empty is beside this asset, named after it.
  const std::string &getLutPath() const;
  void setLutPath(const std::string &path);

  // What was measured: each colour sent and the camera's mean of it, six
  // numbers a colour.
  std::vector<PhColorPatch> getPatches() const;
  void setPatches(const std::vector<PhColorPatch> &patches);
  std::vector<float> getMeasurements() const;
  void setMeasurements(const std::vector<float> &values);
  // Camera pixels the last measurement averaged over.
  int getMeasuredPixels() const;
  void setMeasuredPixels(int pixels);

  // The projector as measured; invalid, with the reason, before.
  PhProjectorColorModel model(std::string *error = nullptr) const;
  // What it is to make, alone or agreeing with Match With.
  bool target(PhProjectorColorTarget &out, std::string *error = nullptr) const;
  // The table, written nowhere. Invalid, with the reason, if it cannot be
  // made.
  PhColorLut makeLut(std::string *error = nullptr) const;

  // On its own thread: the status says when it is done.
  bool measure(std::function<void(bool)> done = {});
  void startMeasure() { measure(); }
  bool measureAndWait();
  void cancelMeasure();
  bool isMeasuring() const;
  float getProgress() const;
  // Writes the table, and those of Match With, and brings each into the
  // project as a LUT asset (the one there already, if there is one). True
  // when all were written.
  bool bakeLut();
  // Writes this one's table to its LUT Path; what was written, or empty.
  std::string writeLut(const PhColorLut &lut);
  void clearMeasurements();

  // What the last measurement found, in words.
  std::string getResult() const;

protected:
  void onEnable() override;
  void onDisable() override;
};
