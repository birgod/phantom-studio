#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <vector>

class PhTypeInfo;

// The public API is what reflection shows: every binding, the MCP tools and
// a plugin's QML reach the engine through it and nothing else. These answer
// questions about that whole surface at once, for tests that keep it from
// drifting and for the generated documentation.

// One line per member, in a fixed order, the same on every platform: types,
// then enums, then module constants and functions. What a reviewer reads to
// see an API change -- `modules` limits it to those modules (empty for all).
PH_API std::string phApiSnapshot(const std::vector<std::string> &modules = {});

// How a reflected type is written in the snapshot and in what the bindings say
// about it: a registered name, List<T> / Map<K, V> for a container, Ref<T> for
// a reference property (refType). "?" for a C++ type reflection never heard
// of, which is itself a finding.
PH_API std::string phApiTypeName(const PhTypeInfo *type);

// A rule the API breaks: where ("Math.Vector3f.length") and which rule.
struct PH_API PhApiFinding {
  std::string where;
  std::string rule;
};

// The rules every reflected name keeps (see the definition for the list).
PH_API std::vector<PhApiFinding>
phApiLint(const std::vector<std::string> &modules = {});

// How much of the API says what it is for (PhMeta::Description).
struct PH_API PhApiCoverage {
  int types = 0, typesDescribed = 0;
  int properties = 0, propertiesDescribed = 0;
  int methods = 0, methodsDescribed = 0;
};
PH_API PhApiCoverage
phApiCoverage(const std::vector<std::string> &modules = {});
