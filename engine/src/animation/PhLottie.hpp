#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhVectorCanvas2d.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

/**
 * @brief An animation in a Lottie file, as After Effects and others export them
 *
 * It is played as the shapes it is made of, not as pictures: sharp at any
 * size, and drawn by PhVectorRenderer2d like whatever else is on the canvas.
 * ThorVG reads the file and works out each frame; expressions run too, within
 * limits. Sounds are left out.
 *
 * Needs no GPU. One thread at a time may use one of these, and any number of
 * threads one each.
 */
class PH_API PhLottie {
public:
  PhLottie();
  ~PhLottie();
  PhLottie(const PhLottie &) = delete;
  PhLottie &operator=(const PhLottie &) = delete;

  // Takes the text of a .json. Pictures and fonts that are files of their own
  // are read from `folder` and those in it; nothing else is, nor anything from
  // a network. False, and nothing loaded, if it is no animation.
  bool load(std::string_view json, const std::string &folder = {});
  // The same from a file; project:// paths work.
  bool open(const std::string &path);
  bool isLoaded() const;

  // Whether a .json is such a file, from what it says of itself.
  static bool isOne(std::string_view json);

  // In its own units.
  float width() const;
  float height() const;
  float frameRate() const;
  // Frames may be shown at any time between two, 0 to this.
  float frameCount() const;
  double duration() const; // in seconds

  // Draws what is seen at `frame` over what is on the canvas; one before its
  // start or after its end is the first or the last. `transform` leads from
  // its own units to the canvas. Cut to its own size.
  void draw(float frame, PhVectorCanvas2d &canvas,
            const PhVectorCanvas2d::Transform &transform);
  // The same, as large as the canvas.
  void draw(float frame, PhVectorCanvas2d &canvas);

  // The pictures it names that are not beside it: they are left out.
  std::vector<std::string> missingPictures() const;

  // Expressions given up so far, because they did not come to an end or took
  // too much: what they are for stays as it is without them.
  uint32_t abandonedExpressions() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
