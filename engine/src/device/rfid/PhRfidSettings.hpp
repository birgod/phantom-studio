#pragma once

#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

#include <map>
#include <string>

// Where RFID keys live.
//
// A node names a key; the bytes are here. Scenes are committed, so a key held
// as a node property would be a key in the repository -- and this section is
// User scope, so the bytes stay out of every committed file as well.
//
// The key's *kind* is not stored with it: the same six bytes can be presented
// as key A on one card and key B on another, so which one a read is performing
// belongs to the read, not to the material. PhRfidKey carries it.
class PH_API PhRfidSettings : public PhSettings {
public:
  // name -> key bytes as hex. The name is what a node refers to; an empty name
  // on a node means the factory default, which is not a secret and not here.
  std::map<std::string, std::string> keys;
};
