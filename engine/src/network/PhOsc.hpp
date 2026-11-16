#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Open Sound Control 1.0: the messages TouchDesigner, Max, Resolume, QLab,
// lighting desks, TouchOSC and the VTuber tools (VMC) send each other, mostly
// over UDP. Only the format lives here; sockets are PhUdpSocket's and
// PhNetworkServer's.
//
// An argument is a PhVariant, by its type tag:
//   i int32   h int64   f float   d double   s S string   c a one-letter string
//   b blob (a string of its bytes)   T F bool   N I null   t timetag (uint64)
//   r m uint32 (a colour, a MIDI message)
// Arrays ([ ]) are flattened into the arguments around them.
struct PhOscMessage {
  std::string address;
  std::vector<PhVariant> arguments;
  // The bundle's timetag when the message came in one; 1 ("now") otherwise.
  uint64_t timetag = 1;
};

// Every message in a packet, those in bundles (nested or not) included, in the
// order they come. False with `error` when the packet is not OSC; messages
// read before the fault are kept.
PH_API bool phOscDecode(std::span<const std::byte> packet,
                        std::vector<PhOscMessage> &out,
                        std::string *error = nullptr);
inline bool phOscDecode(std::string_view packet, std::vector<PhOscMessage> &out,
                        std::string *error = nullptr) {
  return phOscDecode(std::as_bytes(std::span(packet.data(), packet.size())),
                     out, error);
}

// One message as a packet. Arguments by their PhVariant type: integers as i
// (h when they do not fit), float and double as f (d when `doubles` is set: few
// receivers read d), bool as T / F, string as s, an invalid variant as N.
PH_API std::string phOscEncode(const PhOscMessage &message,
                               bool doubles = false);
// Several as one bundle, to be read together.
PH_API std::string phOscEncodeBundle(std::span<const PhOscMessage> messages,
                                     uint64_t timetag = 1,
                                     bool doubles = false);

// Whether an OSC address pattern matches an address: ? one character, * any
// run of them (neither crosses a /), [abc] [a-z] [!abc] one of a set, {foo,bar}
// one of the words. An empty pattern matches everything.
PH_API bool phOscMatch(std::string_view pattern, std::string_view address);

// Words as OSC arguments, the way Max and TouchOSC take a typed line: a whole
// number is an int, another number a float, true / false a bool, "quoted text"
// or anything else a string.
PH_API std::vector<PhVariant> phOscParseArguments(std::string_view text);
// The other way: arguments as one line of words, strings with spaces quoted.
PH_API std::string phOscFormatArguments(std::span<const PhVariant> arguments);
