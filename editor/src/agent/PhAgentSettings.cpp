#include "agent/PhAgentSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhEnum<PhAgentApproval>("AgentApproval")
      .module("Editor")
      .value("AskBeforeEdits", PhAgentApproval::AskBeforeEdits)
      .value("EditAutomatically", PhAgentApproval::EditAutomatically);

  PhType<PhAgentSettings>("AgentSettings")
      .module("Editor")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Editor")
      .type_meta(PhMeta::Category, "AI")
      .property("provider", &PhAgentSettings::provider)
      .meta(PhMeta::Description, "Empty uses the first registered provider.")
      .property("model", &PhAgentSettings::model)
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
            "Added to the agent's system prompt in every session.");
}
