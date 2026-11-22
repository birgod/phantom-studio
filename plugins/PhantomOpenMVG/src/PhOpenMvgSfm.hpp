#pragma once

#include <cv/PhStructureFromMotion.hpp>

// OpenMVG's structure from motion: SIFT features in each photo, matched
// between pairs and kept where the two views' geometry agrees, then the
// cameras placed one by one (Incremental) or all at once from their relative
// motions (Global), and bundle adjusted. Nothing goes through files but the
// engine's progress PLYs, which are thrown away.
class PhOpenMvgSfmProvider final : public PhSfmProvider {
public:
  std::string name() const override { return "OpenMVG"; }
  std::vector<PhSfmMethod> methods() const override;
  bool reconstruct(const std::vector<PhSfmPhoto> &photos,
                   const PhSfmSettings &settings,
                   const std::function<void(const PhSfmProgress &)> &progress,
                   std::stop_token stop, PhSfmReconstruction &out,
                   std::string &error) override;
};
