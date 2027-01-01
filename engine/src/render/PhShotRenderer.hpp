#pragma once

#include "core/PhProvider.hpp"
#include "reflection/PhApi.hpp"

#include <map>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

struct PhSceneShot;

// How good a picture of a PhShotRenderer is to be.
struct PhShotQuality {
  // How many ways of the light are followed from each pixel: with more the
  // picture has less noise and takes as much longer.
  int rays = 128;
  static constexpr int MostRays = 65536;
  // What noise is left is smoothed away.
  bool denoise = true;
  // Another grain for each picture of a movie, else it stands still on it.
  int seed = 0;

  bool operator==(const PhShotQuality &) const = default;
};

// Four floats a pixel, rows from the top: linear light as the shot has it,
// times how much of the pixel is covered, and that.
struct PhShotPicture {
  int width = 0;
  int height = 0;
  std::vector<float> pixels;
};

// Draws scenes in its own way and time, one picture after another: a path
// tracer. On one thread at a time.
class PH_API PhShotRenderer {
public:
  virtual ~PhShotRenderer() = default;

  // False with the reason in `error`. What the shot has and it cannot show it
  // adds to `leftOut`, as PhSceneShot::leftOut. Ends early, and is false, when
  // asked to stop.
  virtual bool render(const PhSceneShot &shot, const PhShotQuality &quality,
                      PhShotPicture &picture,
                      std::map<std::string, int> &leftOut, std::string &error,
                      const std::stop_token &stop) = 0;
};

// A renderer a movie may be rendered with in place of the engine's
// (PhMovieRenderSettings::renderer). A plugin brings it (PhProviderServer).
class PH_API PhShotRendererProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "shot-renderer";

  // Null with the reason in `error`: a machine it does not run on.
  virtual std::unique_ptr<PhShotRenderer> create(std::string &error) = 0;
};
