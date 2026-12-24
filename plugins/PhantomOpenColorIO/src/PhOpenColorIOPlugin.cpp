#include "PhOpenColorIOPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <core/PhProviderServer.hpp>
#include <core/PhString.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhOpenColorIOProvider.hpp"
#include "PhOpenColorIOSettings.hpp"

#include <string>

#include <OpenColorIO/OpenColorIO.h>

namespace OCIO = OCIO_NAMESPACE;

bool PhOpenColorIOPlugin::initialize() {
  auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>();
  if (!providers)
    return false;
  // It writes to stderr otherwise, which nobody sees.
  OCIO::SetLoggingFunction([](const char *message) {
    if (const auto line = PhString::trim(message); !line.empty())
      PH_LOG_INFO("{}", line);
  });
  const auto provider = PhOpenColorIOProvider::shared();
  if (const auto *settings = PhSettingsServer::section<PhOpenColorIOSettings>())
    provider->setConfiguration(settings->builtinConfig, settings->configFile);
  providers->add<PhColorTransformProvider>(provider);
  return true;
}

void PhOpenColorIOPlugin::finalize() { OCIO::ResetToDefaultLoggingFunction(); }

PH_REGISTER_PLUGIN(PhOpenColorIOPlugin)
