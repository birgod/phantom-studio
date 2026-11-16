#include "core/PhVersion.hpp"

#include "PhAppVersion.hpp"
#include "reflection/PhReflection.hpp"
#include "PhBuildStamp.hpp"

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
