#include "PhAudioSettings.hpp"
#include "PhAudioServer.hpp"
#include "PhEngine.hpp"
#include "PhReflection.hpp"

void PhAudioSettings::applied() {
  auto *server = PhEngine::getInstance().getSubsystem<PhAudioServer>();
  if (!server)
    return;

  // Each setter reopens the device only when its own value actually changed,
  // so editing one field costs one reopen rather than two.
  server->setOutputDeviceId(outputDevice);
  server->setFormat({sampleRate, channels, blockSize});
  server->setOutputDevices(outputs);
  server->setInputDevices(inputs);
}

PH_REGISTRATION {
  PhType<PhAudioOutputBinding>("AudioOutputBinding")
      .module("Audio")
      .constructor<>()
      .property("output", &PhAudioOutputBinding::output)
      .property("device", &PhAudioOutputBinding::device)
      .meta(PhMeta::Description,
            "A device id from AudioServer.getOutputDevices. Empty leaves the "
            "output unopened on this machine.");

  PhType<PhAudioInputBinding>("AudioInputBinding")
      .module("Audio")
      .constructor<>()
      .property("input", &PhAudioInputBinding::input)
      .property("device", &PhAudioInputBinding::device)
      .meta(PhMeta::Description,
            "A device id from AudioServer.getInputDevices. Empty is the "
            "default recording device.");

  PhType<PhAudioSettings>("AudioSettings")
      .module("Audio")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Audio")
      .property("outputDevice", &PhAudioSettings::outputDevice)
      .meta(PhMeta::Widget, "audioOutputDevice")
      .meta(PhMeta::Description,
            "Output device, as an id from AudioServer.getOutputDevices. Empty "
            "follows the system default, and so does a device that is not "
            "attached.")
      .property("outputs", &PhAudioSettings::outputs)
      // Edited on the mix page, beside the outputs it is about: a row per
      // output the project declares, including the ones this machine has not
      // been told anything about, which a list of saved rows cannot show.
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "Which device each of the project's other outputs "
            "(AudioMixSettings.outputs) is on this machine.")
      .property("inputs", &PhAudioSettings::inputs)
      // Edited on the mix page, a row per microphone asset the project has.
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "Which device each input (a microphone asset, by id) is on this "
            "machine.")
      .property("sampleRate", &PhAudioSettings::sampleRate)
      .property("channels", &PhAudioSettings::channels)
      .meta(PhMeta::Description,
            "Channels to mix at, placed on the device's first outputs. Never "
            "more than the device has; 0 uses all of them.")
      .property("blockSize", &PhAudioSettings::blockSize)
      .meta(PhMeta::Description,
            "Frames per callback. 0 lets the backend choose; smaller is lower "
            "latency and more risk of dropouts.");
}
