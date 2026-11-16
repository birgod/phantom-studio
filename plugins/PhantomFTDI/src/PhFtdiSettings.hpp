#pragma once

#include <settings/PhSettings.hpp>

#include <string>
#include <vector>

// What to look for beyond the USB ids FTDI ships.
//
// An FTDI part announces itself, so unlike the modules in PhRfidChipSettings
// nothing here has to be declared for the plugin to work at all. What is left
// is the one thing announcing cannot cover: a part re-branded with a customer
// EEPROM answers to an id no standard scan looks for.
//
// ⚠️ There is no "which device to drive" here any more. Every attached part is
// a device of its own and a node names the one it drives -- a rack with three
// cables drives three, which one project-wide setting could never say.
//
// Project scope, because which parts a piece expects to find is part of the
// piece -- the same reasoning that puts a projector's screen name in the
// project.
class PhFtdiSettings : public PhSettings {
public:
  // USB ids to scan for in addition to FTDI's own, as "vid:pid". Needed only
  // for parts programmed with a customer id -- they are FTDI silicon, but no
  // scan of FTDI's ids will ever see them.
  std::vector<std::string> extraIds;
};
