#include "audio/PhMusicalScale.hpp"

#include <initializer_list>

uint16_t phMusicalScaleKeys(PhMusicalScale scale) {
  const auto maskOf = [](std::initializer_list<int> keys) {
    uint16_t mask = 0;
    for (const int key : keys)
      mask = static_cast<uint16_t>(mask | (1u << key));
    return mask;
  };
  switch (scale) {
  case PhMusicalScale::Major:
    return maskOf({0, 2, 4, 5, 7, 9, 11});
  case PhMusicalScale::Minor:
    return maskOf({0, 2, 3, 5, 7, 8, 10});
  case PhMusicalScale::HarmonicMinor:
    return maskOf({0, 2, 3, 5, 7, 8, 11});
  case PhMusicalScale::Dorian:
    return maskOf({0, 2, 3, 5, 7, 9, 10});
  case PhMusicalScale::Mixolydian:
    return maskOf({0, 2, 4, 5, 7, 9, 10});
  case PhMusicalScale::MajorPentatonic:
    return maskOf({0, 2, 4, 7, 9});
  case PhMusicalScale::MinorPentatonic:
    return maskOf({0, 3, 5, 7, 10});
  case PhMusicalScale::Blues:
    return maskOf({0, 3, 5, 6, 7, 10});
  case PhMusicalScale::WholeTone:
    return maskOf({0, 2, 4, 6, 8, 10});
  case PhMusicalScale::Chromatic:
  case PhMusicalScale::Music:
    break;
  }
  return 0xfff;
}

uint16_t phMusicalKeys(PhMusicalScale scale, int root, uint16_t music) {
  if (scale == PhMusicalScale::Music)
    return music;
  const unsigned keys = phMusicalScaleKeys(scale);
  root = (root % 12 + 12) % 12;
  return static_cast<uint16_t>((keys << root | keys >> (12 - root)) & 0xfffu);
}
