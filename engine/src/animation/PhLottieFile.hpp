#pragma once

#include "animation/PhLottie.hpp"
#include "animation/PhLottieMachine.hpp"
#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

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
 */
struct PH_API PhLottieFile {
  // Other values for what the animations leave open: other colours, mostly.
  struct PH_API Theme {
    std::string id;
    std::string name;    // for a person to read
    PhArchive rules;     // as the file has it (PhLottieContents::themed)
    std::string leftOut; // what of it is, as a sentence; mostly nothing
  };
  struct Animation {
    std::string name; // empty in a .json
    // Fonts that came in an archive are in it.
    std::string json;
    std::string theme; // the id of the one it is meant to be shown with
    std::vector<std::shared_ptr<const Theme>> themes; // that are for it
  };
  // In the order of the file. None if it is no such file.
  std::vector<Animation> animations;
  size_t first = 0; // the one to show if nobody chooses
  std::vector<std::shared_ptr<const Theme>> themes;
  // The one of that id, or null.
  std::shared_ptr<const Theme> theme(const std::string &id) const;
  // What a click does. Those that cannot be read are not among them.
  std::vector<std::shared_ptr<const PhLottieMachine>> machines;
  // The one to run if nobody chooses. Null if there is none.
  std::shared_ptr<const PhLottieMachine> machine;
  std::string leftOut; // what of the file is, as a sentence; mostly nothing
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
