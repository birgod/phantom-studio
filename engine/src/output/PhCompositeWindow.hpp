#pragma once

#include "output/PhOutputTarget.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>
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
  // Everything it needs, handed over by the device that built it: the name the
  // show calls this screen, the display id that name resolved to (0 = the
  // primary one), and how it sits there.
  PhCompositeWindow(const std::string &title, uint32_t display, bool fullscreen,
                    int width, int height);
  ~PhCompositeWindow() override;

  PhCompositeWindow(const PhCompositeWindow &) = delete;
  PhCompositeWindow &operator=(const PhCompositeWindow &) = delete;

  // Whether output windows stay above every other window, the pointer hidden
  // over them (the default). Off, they are ordinary windows and the pointer
  // shows over them: for an editor worked on top of the outputs, on a machine
  // with no screen but theirs. Applies to the windows open now and to those
  // opened after. Main thread, where they are opened and closed.
  static void setKeepAbove(bool keepAbove);
  static bool keepAbove();

  PhOutputTargetCaps caps() const override;
  bool open() override;
  void close() override;
  bool closeRequested() const override;
  uint32_t windowId() const override;
  void present(PhOutputCompositor &compositor,
               const std::vector<PhOutputFeed> &layers) override;
  bool lastPresentDelivered() const override;
  std::shared_ptr<PhDisplayClock> displayClock() const override;
  std::string describe() const override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
