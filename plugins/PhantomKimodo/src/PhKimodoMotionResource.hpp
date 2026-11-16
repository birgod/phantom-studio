#pragma once

#include <core/PhDiagnostic.hpp>
#include <math/PhVector.hpp>
#include <resource/PhResource.hpp>

#include <memory>
#include <string>
#include <vector>

// A motion described in words: what Kimodo is asked for, kept as an asset of
// the project so that it can be asked again. Generate writes the motion beside
// it as a BVH asset of the same name (Walk -> Walk.bvh): a figure in a T-pose
// with VRM's bone names, to drop into a scene and retarget onto a humanoid.
// Generating again rewrites that asset in place, so what uses it follows.
//
// Generation takes seconds to a minute and runs in the background; `status`
// says how it went. Each line of `prompt` is one part of the motion,
// `seconds` long, each continuing from the one before.
class PhKimodoMotionResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhKimodoMotionResource();
  ~PhKimodoMotionResource() override;

  const std::string &getPrompt() const;
  void setPrompt(const std::string &prompt);
  double getSeconds() const;
  void setSeconds(double seconds);
  int getSeed() const;
  void setSeed(int seed);
  // 0: the Kimodo settings'.
  int getDiffusionSteps() const;
  void setDiffusionSteps(int steps);
  // Where the root passes on the ground (x, z in metres; the motion starts at
  // the origin facing -Z), evenly in time, the last at the end.
  std::vector<PhVector2f> getWaypoints() const;
  void setWaypoints(std::vector<PhVector2f> waypoints);
  // The BVH asset the last generation wrote (its .asset path); empty before.
  const std::string &getMotion() const;
  void setMotion(const std::string &assetPath);

  PhDiagnostic getStatus() const;
  bool isGenerating() const;

  // Starts generating with the current seed. False when one is running
  // already, or the asset is not saved in the project yet.
  bool generate();
  // The same, with a new seed: another take of the same words.
  bool generateVariation();
  // Downloads Kimodo's weights (6-9 GB, checked against their published
  // SHA-256) into the Kimodo settings' model directory and points the settings
  // at them; `status` follows it. False when a download or generation is
  // running already. Files already there whole are kept.
  bool downloadModels();
};
