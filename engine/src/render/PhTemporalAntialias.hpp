#pragma once

#include "math/PhVector.hpp"
#include "render/PhPostEffects.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

class PhGpuCommandBuffer;
class PhGpuTexture;
struct PhViewMotion;

// Smooths edges and thin lines over several pictures: each is drawn a part of a
// pixel to one side (offset), and laid over the ones before it where what it
// shows was then. In linear light, before a lens or a shutter blurs it.
//
// ⚠️ What bends, streams or is seen through is taken to have moved with what is
// behind it. That it is as bright as nothing there was before, or its old
// colours are not among those round it now, takes them away: it is smoothed
// less, and its edges may be a pixel behind.
class PhTemporalAntialias {
public:
  PhTemporalAntialias();
  ~PhTemporalAntialias();

  PhTemporalAntialias(const PhTemporalAntialias &) = delete;
  PhTemporalAntialias &operator=(const PhTemporalAntialias &) = delete;

  // How far to the side the `step`th picture is drawn, in pixels, less than
  // half of one each way. The 0th is not.
  static PhVector2f offset(uint32_t step);

  // `picture` over those of the same `view` before it, into itself. `metres` is
  // its depth, `moved` PhMotionPicture's or null, and `offset` how far to the
  // side it was drawn. Outside of any pass. At one `time` as often as wanted:
  // each is laid over the step before.
  bool render(PhGpuCommandBuffer &commands, const std::string &view,
              double time, const PhTemporalAntialiasSettings &settings,
              PhGpuTexture &picture, PhGpuTexture &metres, PhGpuTexture *moved,
              const PhViewMotion &motion, const PhVector2f &offset);

private:
  struct Kept;
  std::unordered_map<std::string, Kept> _kept;
};
