#pragma once

#include "codec/movie/PhMovieCodec.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// Which things are at each point of a frame, of several pictures of it.
class PH_API PhThingShares {
public:
  // Of a frame of `points` points.
  void begin(size_t points);
  // One more picture of it, PhViewPasses::marks() and names(). ⚠️ Of more than
  // Slots things at one point those that come last are left out.
  void add(const uint8_t *marks, const std::vector<std::string> &names);
  // After the last. What is seen nowhere is not among the names.
  void end();

  // PhMoviePasses::shares and names.
  const std::vector<PhMoviePasses::Share> &shares() const { return _shares; }
  const std::vector<std::string> &names() const { return _names; }

  static constexpr int Slots = 8;

private:
  using Counts = std::array<PhMoviePasses::Share, Slots>;
  std::vector<Counts> _counts;
  std::vector<PhMoviePasses::Share> _shares;
  std::vector<std::string> _names;
  std::unordered_map<std::string, uint16_t> _known;
};
