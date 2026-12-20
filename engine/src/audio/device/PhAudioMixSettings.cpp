#include "audio/device/PhAudioMixSettings.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"

void PhAudioMixSettings::applied() {
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  if (!server)
    return;
  if (PhAudioBus *master = server->masterBus())
    master->setGain(masterGain);
  // Publishes the mix, master gain included.
  server->setBusLayout(buses);
  server->setOutputNames(outputs);
  server->setRoutes(routes);
}

PH_REGISTRATION {
  PhType<PhAudioBusConfig>("AudioBusConfig")
      .module("Audio")
      .constructor<>()
      .property("name", &PhAudioBusConfig::name)
      .property("channels", &PhAudioBusConfig::channels)
      .meta(PhMeta::Description,
            "How wide the mix is. 0 follows the master mix.")
      .property("gain", &PhAudioBusConfig::gain)
      .property("toMaster", &PhAudioBusConfig::toMaster)
      .meta(PhMeta::Description,
            "Whether the bus is also summed into the master mix, i.e. heard "
            "at the desk. Off for a mix that only feeds an output.");

  PhType<PhAudioRoute>("AudioRoute")
      .module("Audio")
      .constructor<>()
      .property("bus", &PhAudioRoute::bus)
      .meta(PhMeta::Description, "The bus, by name. Empty is the master mix.")
      .property("channel", &PhAudioRoute::channel)
      .meta(PhMeta::Description,
            "The output device channel the bus's first channel lands on, "
            "counted from 0. The rest follow in order.")
      .property("gain", &PhAudioRoute::gain)
      .property("output", &PhAudioRoute::output)
      .meta(PhMeta::Description,
            "Which output's device, by name. Empty is the main output.");

  PhType<PhAudioMixSettings>("AudioMixSettings")
      .module("Audio")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "Project")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Audio")
      // Its own page: a bus is a row with four fields, and the property grid
      // draws lists of single values only.
      .type_meta(PhMeta::SettingsPage, "AudioMixPage.qml")
      .property("masterGain", &PhAudioMixSettings::masterGain)
      .meta(PhMeta::Description, "Gain of the master mix.")
      .property("buses", &PhAudioMixSettings::buses)
      .meta(PhMeta::Description,
            "The buses besides the master mix. A source or an output device "
            "names one; a name that is not listed here is the master mix.")
      .property("outputs", &PhAudioMixSettings::outputs)
      .meta(PhMeta::Description,
            "The outputs besides the main one, by name. Which device each is "
            "on this machine is AudioSettings.outputs.")
      .property("routes", &PhAudioMixSettings::routes)
      .meta(PhMeta::Description,
            "Which bus goes to which channels of the output device. The "
            "master mix goes to the first channels unless a route says "
            "otherwise.");
}
