#pragma once

#include "core/PhRef.hpp"
#include "cv/PhStructureFromMotion.hpp"
#include "reflection/PhApi.hpp"
#include "resource/procedure/PhProcedureResource.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

// Photos of a place -> where each was taken, with what lens, and the points
// they share: structure from motion (PhStructureFromMotion), as a tool.
// Choose a folder of photos, Reconstruct, and the cameras and points come out
// as "Cameras" and "Points" (in a scene, with a Sensor component); Export for
// Splats writes what a Gaussian splatting trainer reads.
//
// The result is a COLMAP model in the project (scans/<name>/sparse/0), read
// again when the project is: hundreds of thousands of points do not belong in
// the asset's own file. The photos are read at most `maxSize` pixels on their
// long side, and the lenses are in that size.
class PhCalibrationBoardResource;

class PH_API PhPhotoReconstructionResource : public PhProcedureResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhPhotoReconstructionResource();
  ~PhPhotoReconstructionResource() override;

  std::vector<PhProcedureStep> getSteps() const override;

  // A folder of photos (project:// works); every picture in it, by name.
  const std::string &getPhotos() const;
  void setPhotos(const std::string &folder);
  // The photos in it, by name.
  std::vector<std::string> getPhotoNames() const;
  int getPhotoCount() const;

  const std::string &getMethod() const;
  void setMethod(const std::string &method);
  std::string getMethodListStr() const;
  PhSfmLensModel getLensModel() const;
  void setLensModel(PhSfmLensModel model);
  // Whether every photo was taken with one lens at one zoom.
  bool getOneLens() const;
  void setOneLens(bool one);
  float getFieldOfView() const;
  void setFieldOfView(float degrees);
  PhSfmDensity getDensity() const;
  void setDensity(PhSfmDensity density);
  PhSfmMatching getMatching() const;
  void setMatching(PhSfmMatching matching);
  int getNeighbours() const;
  void setNeighbours(int count);
  int getMaxSize() const;
  void setMaxSize(int pixels);
  std::map<std::string, std::string> getOptions() const;
  void setOptions(const std::map<std::string, std::string> &options);

  // Where the model is kept (a folder holding cameras.txt...). Saved; set by
  // Reconstruct.
  const std::string &getModel() const;
  void setModel(const std::string &folder);

  // On a thread of its own; the status says how it goes.
  bool reconstruct();
  void startReconstruct() { reconstruct(); }
  void cancel();
  // Runs it and waits: for scripts and tests. False when it did not finish.
  bool reconstructAndWait();
  bool isBusy() const;

  bool hasResult() const;
  PhSfmReconstruction getResult() const;
  // The photo each of the result's indices (PhSfmView::photo) is, by name.
  std::vector<std::string> getResultNames() const;
  int getPlacedCount() const;
  int getPointCount() const;
  float getMeanError() const;
  // Each placed photo's camera (scene axes) -> the reconstruction, by name.
  std::vector<std::string> getPlacedNames() const;
  PhMatrix4f getPose(const std::string &photo) const;

  // To metres, by a calibration board in the photos (phSfmScaleFromBoard).
  // On the same thread as Reconstruct; the model in the project is
  // rewritten scaled.
  PhRef<PhCalibrationBoardResource> getScaleBoard() const;
  void setScaleBoard(PhRef<PhCalibrationBoardResource> board);
  bool scaleToBoard();
  void startScaleToBoard() { scaleToBoard(); }
  bool scaleToBoardAndWait();
  // By a factor known some other way.
  bool scaleModel(float factor);
  bool isScaled() const;
  float getScaledBy() const;

  // A surface through the points (PhPointCloudSurface), its normals turned
  // towards the photos that saw them, written as a .glb.
  const std::string &getSurfaceMethod() const;
  void setSurfaceMethod(const std::string &method);
  std::string getSurfaceMethodListStr() const;
  int getSurfaceDepth() const;
  void setSurfaceDepth(int depth);
  float getSurfaceTrim() const;
  void setSurfaceTrim(float fraction);
  // Where Build Surface writes (.glb); empty names one in the project's scans
  // folder beside the model. Set to what it wrote.
  const std::string &getSurfaceFile() const;
  void setSurfaceFile(const std::string &path);
  // On the same thread as Reconstruct; the status says how it goes.
  bool buildSurface();
  void startBuildSurface() { buildSurface(); }
  bool buildSurfaceAndWait();
  bool hasSurface() const;

  // Where Export for Splats writes (an images folder and sparse/0).
  const std::string &getExportFolder() const;
  void setExportFolder(const std::string &folder);
  bool exportForSplats();

protected:
  void onEnable() override;
  void onDisable() override;
};
