#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <vector>

// Something the engine chooses by name among the ones there are: a physics
// backend, an ML backend, a way of finding faces. A plugin brings most of them
// (PhProviderServer). Each kind's interface derives from this and names its
// kind:
//
//     class PhFaceProvider : public PhProvider {
//     public:
//       static constexpr std::string_view kKind = "face";
//       ...
//
// The kind is also what a property that picks one by name says
// (PhMeta::ProviderKind), which is how an export knows whose it is.
class PH_API PhProvider {
public:
  virtual ~PhProvider() = default;

  virtual std::string name() const = 0;
  // Further names a project picks it by: the ways it offers ("OpenCV YuNet"),
  // when a property names the way rather than the provider.
  virtual std::vector<std::string> offeredNames() const { return {}; }
};
