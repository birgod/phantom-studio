#include "PhLaserLink.hpp"

#include <algorithm>
#include <thread>

PhLaserLink::~PhLaserLink() = default;
PhLaserSearch::~PhLaserSearch() = default;

namespace {

class SimulatedLink final : public PhLaserLink {
public:
  bool work(Clock::time_point end, const Orders &orders,
            PhLaserStream &stream) override {
    while (true) {
      const auto now = Clock::now();
      const PhLaserOrder order = orders();
      if (order.armed && !_playing) {
        stream.restart();
        _last = now;
      }
      _playing = order.armed;
      if (_playing) {
        // Never more than a tenth of a second's: a computer that slept does not
        // catch up.
        const double passed =
            std::min(std::chrono::duration<double>(now - _last).count(), 0.1);
        const auto count = static_cast<size_t>(passed * order.rate);
        if (count > 0) {
          _points.clear();
          stream.take(count, _points);
          _last = now;
        }
      }
      if (now >= end)
        return true;
      std::this_thread::sleep_until(
          std::min(end, now + std::chrono::milliseconds(5)));
    }
  }
  bool isConnected() const override { return true; }
  bool isPlaying() const override { return _playing; }
  std::string describe() const override { return "a simulated projector"; }

private:
  bool _playing = false;
  Clock::time_point _last{};
  std::vector<PhLaserPoint> _points;
};

} // namespace

std::unique_ptr<PhLaserLink> phLaserSimulatedLink() {
  return std::make_unique<SimulatedLink>();
}
