#pragma once

#include <string>
#include <vector>

// What a GDTF file (DIN SPEC 15800, General Device Type Format) says about how
// a light is commanded: its modes, and the channels of each. Its models,
// wheels and photometry are not read.
struct PhGdtfRange {
  std::string name;  // "Open", "Gobo 3"
  double from = 0.0; // 0..1
};

struct PhGdtfChannel {
  // What it does ("Dimmer", "Gobo1"), and of which part when several do that
  // ("Pixel 1_Dimmer"). Empty for one that does nothing.
  std::string name;
  std::vector<int> bytes; // where, from the light's address on; coarse first
  double idle = 0.0;      // 0..1: its default
  std::vector<PhGdtfRange> ranges;
};

struct PhGdtfMode {
  std::string name;
  int footprint = 0;
  std::vector<PhGdtfChannel> channels; // in the order of their bytes
  // Channels it has at a second address (another DMX break), which are not in
  // the list.
  int elsewhere = 0;
};

struct PhGdtfFixture {
  std::string name;
  std::string manufacturer;
  std::vector<PhGdtfMode> modes;

  const PhGdtfMode *find(const std::string &mode) const;
};

// False with `why`, for a person, when it is not one.
bool phReadGdtf(const std::string &path, PhGdtfFixture &fixture,
                std::string &why);
// The same from the description.xml in it.
bool phReadGdtfDescription(const std::string &xml, PhGdtfFixture &fixture,
                           std::string &why);

// Its channels a line each, with where they are and what their ranges mean.
std::string phGdtfInWords(const PhGdtfMode &mode);
