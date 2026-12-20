#pragma once

#include <reflection/PhReflection.hpp>
#include <settings/PhSettings.hpp>
#include <settings/PhSettingsMeta.hpp>

#include <string>

// What PhTestPluginA registers: something of every kind a module can hold.

enum class PhTestPluginKind { Small, Large };

struct PhTestPluginThing {
  int size = 4;
  PhTestPluginKind kind = PhTestPluginKind::Small;
};

class PhTestPluginSettings : public PhSettings {
public:
  int quality = 1;
};

// A static of vague linkage: GCC gives it a symbol that is unique in the
// process, and the loader keeps such a library after its last dlclose(). Most
// real plugins have one, through some template.
template <typename T> struct PhTestPluginResident {
  static inline volatile bool used = false;
};
