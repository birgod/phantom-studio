#pragma once

#include <render/PhShotRenderer.hpp>

#include <filesystem>
#include <memory>

// Draws with Cycles, on the GPU where it can and else on the processor.
class PhCyclesRenderer : public PhShotRenderer {
public:
  explicit PhCyclesRenderer(const std::filesystem::path &kernels);
  ~PhCyclesRenderer() override;

  // False with the reason in `error` where nothing here runs it.
  bool open(bool onProcessor, std::string &error);

  bool render(const PhSceneShot &shot, const PhShotQuality &quality,
              PhShotPicture &picture, std::map<std::string, int> &leftOut,
              std::string &error, const std::stop_token &stop) override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
