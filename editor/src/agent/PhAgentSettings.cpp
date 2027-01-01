#include "agent/PhAgentSettings.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <ai/PhAiOptions.hpp>
#include <ai/PhAiProvider.hpp>
#include <ai/PhAiServer.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

std::string PhAgentSettings::providerOptions() const {
  const auto *server = PhEditor::engine().findSubsystem<PhAiServer>();
  if (!server)
    return {};
  const auto fallback = server->findDefaultProvider();
  std::string options = "\tDefault";
  if (fallback)
    options += " (" + fallback->displayName() + ")";
  bool listed = provider.empty();
  for (const std::string &name : server->providerNames()) {
    const auto one = server->findProvider(name);
    if (!one || !one->can(PhAiNeed::Chat))
      continue;
    listed = listed || name == provider;
    options += "\n" + name + "\t" + one->displayName();
  }
  // Its plugin may be off for now.
  if (!listed)
    options += "\n" + provider;
  return options;
}

std::string PhAgentSettings::modelOptions() const {
  return phAiModelOptions(provider, model);
}

PH_REGISTRATION {
  PhEnum<PhAgentApproval>("AgentApproval")
      .module("Editor")
      .value("AskBeforeEdits", PhAgentApproval::AskBeforeEdits)
      .value("EditAutomatically", PhAgentApproval::EditAutomatically);

  PhType<PhAgentSettings>("AgentSettings")
      .module("Editor")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Editor")
      .typeMeta(PhMeta::Category, "AI")
      .property("provider", &PhAgentSettings::provider)
      .meta(PhMeta::OptionsMethod, "providerOptions")
      .meta(PhMeta::Description, "Empty uses the first registered provider.")
      .property("model", &PhAgentSettings::model)
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::OptionsMethod, "modelOptions")
      .meta(PhMeta::Description, "Empty uses the provider's default.")
      .property("approval", &PhAgentSettings::approval)
      .meta(PhMeta::Description,
            "Whether tools that change the project wait for your approval.")
      .property("attachSelection", &PhAgentSettings::attachSelection)
      .meta(PhMeta::Description,
            "Tell the agent what is selected in the editor.")
      .property("instructions", &PhAgentSettings::instructions)
      .meta(PhMeta::Widget, "code")
      .meta(PhMeta::Description,
            "Added to the agent's system prompt in every session.")
      .method("providerOptions", &PhAgentSettings::providerOptions)
      .method("modelOptions", &PhAgentSettings::modelOptions);
}
