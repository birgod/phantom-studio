#pragma once

#include <settings/PhSettings.hpp>

#include <string>

enum class PhAgentApproval {
  AskBeforeEdits,    // every tool that changes something waits for a click
  EditAutomatically, // Phantom's own tools run; anything else still asks
};

// How the Agent panel talks to an agent.
//
// User scope: which provider and how much to trust it is a person's choice,
// not the project's. Editor domain: headless agents (PhAgentNode) are
// configured on the node.
class PhAgentSettings : public PhSettings {
public:
  std::string provider; // empty = the first registered provider
  std::string model;    // empty = the provider's default
  PhAgentApproval approval = PhAgentApproval::AskBeforeEdits;
  bool attachSelection = true;
  std::string instructions; // appended to the built-in system prompt

  // For dropdowns: the providers that chat, and the chosen one's models.
  std::string providerOptions() const;
  std::string modelOptions() const;
};
