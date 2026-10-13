#include "PhVersion.hpp"
#include "PhBuildStamp.hpp"
#include "PhReflection.hpp"

#ifndef PH_APP_NAME
#define PH_APP_NAME "Phantom Studio"
#endif
#ifndef PH_APP_VERSION
#define PH_APP_VERSION "0.0.0"
#endif

std::string PhVersion::name() { return PH_APP_NAME; }

std::string PhVersion::version() { return PH_APP_VERSION; }

std::string PhVersion::commit() { return PH_GIT_COMMIT; }

std::string PhVersion::full() { return version() + "#" + commit(); }

std::string PhVersion::copyright() { return PH_APP_COPYRIGHT; }

PH_REGISTRATION {
  PhType<PhVersion>("Version")
      .module("Core")
      .static_method("name", &PhVersion::name)
      .static_method("version", &PhVersion::version)
      .static_method("commit", &PhVersion::commit)
      .static_method("full", &PhVersion::full)
      .static_method("copyright", &PhVersion::copyright);
}
