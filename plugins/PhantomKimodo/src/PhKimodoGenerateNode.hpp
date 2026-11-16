#pragma once

#include <scene/graph/PhAsyncGraphNode.hpp>

#include <memory>
#include <string>

// Generates a motion from words (Kimodo) when executed and writes it as a BVH
// at `path`: a figure in a T-pose with VRM's bone names, which a retarget puts
// on any humanoid. Each line of `prompt` is one part of the motion, `seconds`
// long (at most 10), each continuing from the one before. The same `seed` and
// prompt make the same motion. Inputs: "trigger" (exec), "prompt", "seconds",
// "seed". Outputs: "path" (the file written), "error", "done" and "failed"
// (exec).
class PhKimodoGenerateNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhKimodoGenerateNode();
  ~PhKimodoGenerateNode() override;

  const std::string &getPath() const;
  void setPath(const std::string &path);
  // 0: the Kimodo settings' steps.
  int getDiffusionSteps() const;
  void setDiffusionSteps(int steps);

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
