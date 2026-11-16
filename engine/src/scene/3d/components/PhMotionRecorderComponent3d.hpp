#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>

// Takes down the motion of the figure under this node and writes it as a BVH:
// turn `recording` on, then off, and the file is at `path`. What is recorded is
// the pose as it is finally shown each step -- after animation, retargeting
// and IK -- so a character following a motion capture device records the
// device's take on that character, and an imported animation records as
// itself.
//
// The skeleton is every node under this one except a leaf that only holds a
// mesh; a leaf is written as where its bone ends (a BVH End Site). Its rest is
// where it stood when the recorder first saw it (as the scene loads, or the
// tree under it changed): before anything played. At rest the
// BVH stands as the figure does when saved, so it imports back to the same
// skeleton -- under a still node, as every imported model is, which is where
// a recorder goes to record it again.
class PH_API PhMotionRecorderComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void start();
  void finish();

public:
  PhMotionRecorderComponent3d();
  ~PhMotionRecorderComponent3d() override;

  PhMotionRecorderComponent3d(const PhMotionRecorderComponent3d &) = delete;
  PhMotionRecorderComponent3d &
  operator=(const PhMotionRecorderComponent3d &) = delete;

  const std::string &getPath() const;
  void setPath(const std::string &path);
  // On starts a take; off writes it to `path`.
  bool getRecording() const;
  void setRecording(bool recording);
  // Frames per second in the file; the steps taken down are resampled to it.
  double getFrameRate() const;
  void setFrameRate(double rate);

  int getFrameCount() const;
  PhDiagnostic getStatus() const;

  void onUpdateContent() override;
  void lateUpdateContent() override;

protected:
  void onLoad() override;
  void onUnload() override;
};
