#include "output/PhCompositeWindow.hpp"

#include "PhEngine.hpp"
#include "os/PhDisplay.hpp"
#include "render/PhOutputCompositor.hpp"

#include <iostream>
#include <optional>
#include <vector>

#include <gtest/gtest.h>

// An output window carries HDR only on a display Windows (or the compositor)
// has in HDR mode, which is a fact about the desk, not the show. What the
// window promises either way: it opens, it says what it actually shows, and
// what it shows is SDR or PQ -- never a signal the display was not given.
namespace {

class PhCompositeWindowTest : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }

  // Open a small window asking for `color`, present one frame into it, and
  // report what it says it carried.
  PhColorSpace openAndPresent(PhOutputColor color) {
    PhCompositeWindow window("PhCompositeWindowTest", 0, false, 320, 180);
    window.setOutputColor(color);
    if (!window.open()) {
      ADD_FAILURE() << "the window did not open";
      return {};
    }
    PhOutputCompositor compositor;
    // A frame with nothing on it still goes through the signal's encoding:
    // the clear colour is encoded for it.
    window.present(compositor, {});
    const PhColorSpace signal = window.signalColor();
    window.close();
    return signal;
  }
};

bool PhCompositeWindowTest::_engineReady = false;

} // namespace

TEST_F(PhCompositeWindowTest, AnSdrWindowShowsSdr) {
  EXPECT_EQ(openAndPresent(PhOutputColor::Sdr), PhColorSpace{});
}

TEST_F(PhCompositeWindowTest, AnHdrWindowShowsPqOrFallsBackToSdr) {
  const PhColorSpace pq = phOutputColorSpace(PhOutputColor::Pq);
  // Where the screen says its HDR is off, a PQ picture would be shown as SDR
  // by the system, blown out: the window has to fall back itself.
  const std::optional<bool> screenHdr = PhDisplay::primary().hdr;
  for (const auto color : {PhOutputColor::Pq, PhOutputColor::Hlg}) {
    const PhColorSpace signal = openAndPresent(color);
    // A display takes PQ, so HLG is shown as PQ; without HDR mode, SDR.
    EXPECT_TRUE(signal == pq || signal == PhColorSpace{})
        << "transfer " << static_cast<int>(signal.transfer) << ", primaries "
        << static_cast<int>(signal.primaries);
    if (screenHdr && !*screenHdr)
      EXPECT_EQ(signal, PhColorSpace{}) << "HDR is off for this screen";
    std::cout << "[          ] asked for " << static_cast<int>(color)
              << ", shows " << (signal.isHdr() ? "HDR10 (PQ)" : "SDR")
              << " on this display (its HDR: "
              << (!screenHdr   ? "not said"
                  : *screenHdr ? "on"
                               : "off")
              << ")\n";
  }
}
