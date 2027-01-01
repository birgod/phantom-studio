#pragma once

#include "output/PhNamedValue.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// Which values go together.
enum class PhVariationMix : uint8_t {
  Every,      // each of one line with each of the others
  SideBySide, // the first of every line, then the second of every line
  Random,     // so many, each with a value of every line by chance
};

// A show rendered over and over with other values: a line for each that
// changes, its name as PhNamedValue has it, and what it is to be:
//
//   Lamp.intensity = 1, 3, 10
//   Lamp.intensity = 1..10 x 5           five from 1 to 10, both with them
//   Lamp.intensity = 0..10 step 2.5
//   Lamp.color = [1,0,0]..[0,0,1] x 4
//   Title.text = "Hello, you", Goodbye
//
// A range without a number of steps is for what is picked by chance: anything
// in it.
struct PH_API PhVariationSettings {
  std::vector<std::string> values;
  PhVariationMix mix = PhVariationMix::Every;
  int count = 10; // of those by chance
  // The same ones again for the same seed; with a higher count, they and more.
  int seed = 1;
  // How many are rendered at the same time, each by a program of its own with
  // the memory that takes.
  int atOnce = 1;
  static constexpr int MostAtOnce = 8;
  static constexpr size_t Most = 1000;
};

struct PH_API PhVariations {
  std::vector<std::string> names;
  // For each of them the value of every name, in order.
  std::vector<std::vector<std::string>> rows;
  // How many belong side by side in a picture of all; 0 for no matter.
  int across = 0;

  std::vector<PhNamedValue> valuesOf(size_t row) const;
};

// Empty with `error` set for a line that cannot be read, and for more than
// PhVariationSettings::Most.
PH_API PhVariations phVariations(const PhVariationSettings &settings,
                                 std::string &error);

// Where they go when the movie would go to `file`: into a folder of its name,
// "Room/Room_001.mp4", with a table of what each was rendered with and a
// picture of all.
class PH_API PhVariationFiles {
public:
  explicit PhVariationFiles(const std::filesystem::path &file);
  std::filesystem::path movie(size_t row) const;
  std::filesystem::path table() const;
  std::filesystem::path overview() const;
  // While they are rendered: a picture out of that one.
  std::filesystem::path still(size_t row) const;

private:
  std::filesystem::path _folder;
  std::string _name;
  std::string _rest; // ".mp4", ".####.png"
};
