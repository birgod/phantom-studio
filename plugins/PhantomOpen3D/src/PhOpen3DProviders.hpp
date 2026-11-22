#pragma once

#include <cv/PhPointCloudRegistration.hpp>
#include <cv/PhPointCloudSurface.hpp>

// Open3D's Poisson (Kazhdan's screened Poisson) and ball pivoting.
class PhOpen3DSurfaceProvider final : public PhSurfaceProvider {
public:
  std::string name() const override { return "Open3D"; }
  std::vector<PhSurfaceMethod> methods() const override;
  bool build(const PhPointCloud &points, const PhSurfaceSettings &settings,
             std::stop_token stop, PhMesh3d &out, std::string &error) override;
};

// Open3D's FPFH features matched by RANSAC or by Fast Global Registration,
// finished with point to plane ICP.
class PhOpen3DRegistrationProvider final : public PhRegistrationProvider {
public:
  std::string name() const override { return "Open3D"; }
  std::vector<PhRegistrationMethod> methods() const override;
  bool align(const PhPointCloud &source, const PhPointCloud &target,
             const PhRegistrationSettings &settings, std::stop_token stop,
             PhRegistration &out, std::string &error) override;
};
