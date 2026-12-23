#include "PhShaderGraphPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <core/PhProviderServer.hpp>
#include <os/PhFilePath.hpp>
#include <render/PhPointCode.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/graph/PhCompiledGraphResource.hpp>
#include "PhShaderCross.hpp"

#include <memory>

bool PhShaderGraphPlugin::initialize() {
  if (_initialized)
    return false;
  auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>();
  if (!providers)
    return false;
  auto compiler = std::make_shared<PhShaderCross>(
      PhFilePath::toUtf8(PhFilePath::pluginRoot("ShaderGraph")));
  if (!compiler->isAvailable()) {
    PH_LOG_ERROR("The Shader Graph plugin has no shadercross in it");
    return false;
  }
  providers->add<PhShaderGraphCompiler>(std::move(compiler));
  _initialized = true;

  // The graphs and the code already open waited for a compiler.
  PhPointCode::buildAll();
  if (auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>())
    for (const std::string &id : resources->createdIds())
      if (auto graph = std::dynamic_pointer_cast<PhCompiledGraphResource>(
              resources->findById(id));
          graph && graph->isLoaded())
        graph->build();
  return true;
}

void PhShaderGraphPlugin::finalize() { _initialized = false; }
