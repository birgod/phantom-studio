#pragma once

#include <plugin/PhPlugin.hpp>

// Home Assistant: one as an asset (PhHomeAssistantResource.hpp) and graph nodes
// that follow its entities and call its actions (PhHomeAssistantNodes.hpp).
class PhHomeAssistantPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhHomeAssistantPlugin)
