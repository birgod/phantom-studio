#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

// The lights of a rig and where each listens, as a list with a fixture a line:
//
//   <universe>.<address> <name> [x<count>]: <channel> <channel> ...
//
//   1.1    Spot 1: Dimmer Pan:16=0.5 Tilt:16=0.5 _ Shutter=1
//   1.101  Par x8: Dimmer Red Green Blue
//   2.1    Fogger: Fog:switch
//   3.1    Wash x4: @Aura
//
// The channels are in the order of the fixture's own, from its address on.
// Each becomes an actuator called "<fixture>/<channel>": "Spot 1/Dimmer".
//   :16      two channels, coarse then fine (a moving head's pan)
//   :switch  off or on, nothing between (a relay, a fog machine)
//   =<0..1>  what it is while nothing commands it; 0 unless said
//   _        a channel left alone, at 0
// Or they are those of a type that is described elsewhere, "@" and its name.
// "x8" is eight of them one after another, called "Par 1" to "Par 8". Addresses
// are as on the fixture's display, from 1. A '#' at the start of a line, or
// between spaces, begins a comment.
struct PhDmxChannel {
  std::string name;       // empty: nothing commands it, it stays idle
  std::vector<int> bytes; // where, from the fixture's address; coarse first
  bool isSwitch = false;
  double idle = 0.0; // 0..1
};

// The channels of a kind of fixture.
struct PhDmxFixtureChannels {
  int footprint = 0;
  std::vector<PhDmxChannel> channels;
};
// Those of the type of this name, or why there are none.
using PhDmxFixtureTypes = std::function<std::optional<PhDmxFixtureChannels>(
    const std::string &name, std::string &why)>;

struct PhDmxFixture {
  std::string name;
  int universe = 1;
  int address = 1; // 1 to 512
  int footprint = 0;
  std::vector<PhDmxChannel> channels;
};

// What is wrong with a line is added to `problems` ("line 3: ..."), and the
// fixture is left out: one that does not fit in its universe, that lies over
// another, or whose name is taken.
std::vector<PhDmxFixture>
phDmxParseFixtures(const std::string &text,
                   std::vector<std::string> *problems = nullptr,
                   const PhDmxFixtureTypes &types = {});
