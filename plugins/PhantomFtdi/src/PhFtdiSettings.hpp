#pragma once

#include <PhSettings.hpp>
#include <string>
#include <vector>

// Which FTDI device this project drives, and what to look for beyond the ids
// FTDI ships.
//
// An FTDI part announces itself, so unlike the modules in PhRfidChipSettings
// nothing here has to be declared for the plugin to work at all. The two
// fields exist because announcing is not the same as being unambiguous: a rack
// with three FT232H cables offers three identical answers, and a part
// re-branded with a customer EEPROM answers to an id no standard scan looks
// for.
//
// Project scope, because which cable drives what is part of the piece -- the
// same reasoning that puts a projector's screen name in the project.
class PhFtdiSettings : public PhSettings {
public:
  // The device to drive: its serial, its product string, or "0403:6014".
  // Empty means the first one found, which is the right answer whenever there
  // is only one.
  std::string device;

  // USB ids to scan for in addition to FTDI's own, as "vid:pid". Needed only
  // for parts programmed with a customer id -- they are FTDI silicon, but no
  // scan of FTDI's ids will ever see them.
  std::vector<std::string> extraIds;
};
