#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

struct PhVolumeFlow;

// The air of a volume where the CPU can ask for it, as it was a moment ago.
struct PH_API PhAirGrid {
  std::array<uint32_t, 3> cells{};
  float cell = 0.0f; // metres
  // Halves, as the texture has them (PhVolumeFlow): one more each way than
  // there are cells, x first, then y, and of each the air that goes through its
  // side towards -x, -y and -z.
  std::vector<std::array<uint16_t, 4>> sides;

  // How fast it goes at `position` in the volume's own frame, in metres a
  // second, as air_field.hlsli has it.
  PhVector3f at(const PhVector3f &position) const;
};

// Brings the air back from the GPU, one picture after another.
class PH_API PhAirReader {
public:
  // Asks for the air as it is now, and has that of a picture or two before; if
  // it `waits`, it has that of now. Outside any pass, on the thread that works
  // the volume out.
  void read(const PhVolumeFlow &flow, bool waits);
  void clear() { _grid.reset(); }
  // Null when there is none yet.
  const std::shared_ptr<const PhAirGrid> &grid() const { return _grid; }

private:
  std::shared_ptr<const PhAirGrid> _grid;
};
