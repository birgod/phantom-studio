#include "ai/PhMcpSettings.hpp"

#include "PhEngine.hpp"
#include "ai/PhMcpServer.hpp"
#include "ai/PhToolCatalog.hpp"
#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"

std::string PhMcpSettings::addressOptions() const {
  return "127.0.0.1\t127.0.0.1 (this machine only)\n"
         "0.0.0.0\t0.0.0.0 (every network)";
}

std::string PhMcpSettings::toolOptions() const {
  std::string options;
  if (auto *server = PhEngine::instance().findSubsystem<PhMcpServer>())
    for (const std::string &name : server->catalog().names())
      options += (options.empty() ? "" : "\n") + name;
  return options;
}

void PhMcpSettings::applied() {
  if (auto *server = PhEngine::instance().findSubsystem<PhMcpServer>())
    server->applySettings();
}

PH_REGISTRATION {
  PhType<PhMcpSettings>("McpSettings")
      .module("AI")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "AI")
      .typeMeta(PhMeta::SettingsTitle, "MCP Server")
      .typeMeta(PhMeta::Description,
                "The MCP endpoint AI tools and remote management drive the "
                "live project through.")
      .property("inEditor", &PhMcpSettings::inEditor)
      .meta(PhMeta::Label, "In the Editor")
      .meta(PhMeta::Description,
            "Serve it while the editor runs, for AI tools at this machine.")
      .property("inRuntime", &PhMcpSettings::inRuntime)
      .meta(PhMeta::Label, "In the Runtime")
      .meta(PhMeta::Description,
            "Serve it while the runtime (PhantomRuntime) runs a show, to "
            "manage the show from elsewhere.")
      .property("address", &PhMcpSettings::address)
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::OptionsMethod, "addressOptions")
      .meta(PhMeta::Description,
            "The address it listens on: 127.0.0.1 for this machine only, "
            "0.0.0.0 for every network. Off this machine it needs a token.")
      .property("port", &PhMcpSettings::port)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .property("token", &PhMcpSettings::token)
      .meta(PhMeta::Secret)
      .meta(PhMeta::Description,
            "Required of clients when set (Authorization: Bearer <token>).")
      .property("tools", &PhMcpSettings::tools)
      .meta(PhMeta::OptionsMethod, "toolOptions")
      .meta(PhMeta::Description, "Tools to expose. Empty exposes all of them.")
      .property("runtimeActions", &PhMcpSettings::runtimeActions)
      .meta(PhMeta::Description,
            "Let a caller of the runtime's endpoint call methods: play, stop, "
            "capture. Looking is always allowed.")
      .property("runtimeEdits", &PhMcpSettings::runtimeEdits)
      .meta(PhMeta::Description,
            "Let a caller of the runtime's endpoint edit: set properties and "
            "run commands. Off, a show cannot be changed from outside.")
      .method("addressOptions", &PhMcpSettings::addressOptions)
      .meta(PhMeta::ReadOnly)
      .method("toolOptions", &PhMcpSettings::toolOptions)
      .meta(PhMeta::ReadOnly);
}
