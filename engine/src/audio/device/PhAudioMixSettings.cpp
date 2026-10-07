#include "PhAudioMixSettings.hpp"
#include "PhAudioServer.hpp"
#include "PhEngine.hpp"
#include "PhReflection.hpp"

void PhAudioMixSettings::applied() {
  auto *server = PhEngine::getInstance().getSubsystem<PhAudioServer>();
  if (!server)
    return;
  if (PhAudioBus *master = server->masterBus())
    master->setGain(masterGain);
  // Publishes the mix, master gain included.
  server->setBusLayout(buses);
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
            "names one; a name that is not listed here is the master mix.");
}
