#pragma once

#include <plugin/PhPlugin.hpp>

// MQTT: a broker as an asset (PhMqttConnectionResource.hpp) and graph nodes
// that listen and publish through it (PhMqttNodes.hpp).
class PhMQTTPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhMQTTPlugin)
