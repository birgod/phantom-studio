#pragma once

#include <render/PhShotRenderer.hpp>

#include <filesystem>

class PhCyclesProvider : public PhShotRendererProvider {
public:
  // `kernels`: the folder with the "source" its kernels are compiled from.
  // Empty: the one beside the module. `onProcessor` leaves the GPU alone, which
  // takes longer for a picture and no time to get ready.
  explicit PhCyclesProvider(std::filesystem::path kernels = {},
                            bool onProcessor = false);

  std::string name() const override { return "Cycles"; }
  std::unique_ptr<PhShotRenderer> create(std::string &error) override;

private:
  std::filesystem::path _kernels;
  bool _onProcessor = false;
};
