#pragma once

#include "PhApi.hpp"
#include "PhOutputTarget.hpp"
#include <memory>
#include <vector>

// An SDL window as an output target: acquire the swapchain once, composite its
// layers into it, present once.
//
// A swapchain can only be acquired once per frame per window, so outputs
// sharing a display cannot present independently -- which is why one window
// takes several layers rather than each output owning a window. (On Wayland the
// alternative is impossible anyway: a client cannot place its own windows, so
// "one window per tile at chosen coordinates" has nowhere to go.)
class PH_API PhCompositeWindow : public PhOutputTarget {
public:
  explicit PhCompositeWindow(const PhOutputTargetParams &params);
  ~PhCompositeWindow() override;

  PhCompositeWindow(const PhCompositeWindow &) = delete;
  PhCompositeWindow &operator=(const PhCompositeWindow &) = delete;

  bool open() override;
  void close() override;
  bool closeRequested() const override;
  void present(PhLayerCompositor &compositor,
               const std::vector<PhCompositeLayer> &layers) override;
  std::string describe() const override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
