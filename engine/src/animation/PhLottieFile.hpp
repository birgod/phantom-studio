#pragma once

#include "animation/PhLottie.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

/**
 * @brief What a file of Lottie animations holds
 *
 * One of them in a .json. One or more in a .lottie (dotLottie, versions 1 and
 * 2): a zip archive of them with their pictures and fonts, and a manifest that
 * lists them. Which of the two it is, its first bytes say and not its name.
 *
 * The themes of an archive (other values for what an animation leaves open)
 * are not applied, and its state machines (what a click does) not run.
 */
struct PH_API PhLottieFile {
  struct Animation {
    std::string name; // empty in a .json
    // Fonts that came in an archive are in it.
    std::string json;
    std::string theme; // the one it is meant to be shown with; mostly none
  };
  // In the order of the file. None if it is no such file.
  std::vector<Animation> animations;
  size_t first = 0; // the one to show if nobody chooses
  // Where the pictures and fonts of a .json are; none are looked for beside an
  // archive.
  std::string folder;
  // Those an archive brought.
  std::shared_ptr<const PhLottie::Packed> packed;

  // `bytes` are the whole file, and `path` is where it was.
  static PhLottieFile read(std::string bytes, const std::string &path);
  // Whether it is such a file, from what it says of itself.
  static bool isOne(std::string_view bytes);
};
