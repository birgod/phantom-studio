#include "PhAudioSettings.hpp"
#include "PhAudioServer.hpp"
#include "PhEngine.hpp"
#include "PhReflection.hpp"

void PhAudioSettings::applied() {
  auto *server = PhEngine::getInstance().getSubsystem<PhAudioServer>();
  if (!server)
    return;

  // Each setter reopens the device only when its own value actually changed,
  // so editing one field costs one reopen rather than three.
  if (!backend.empty())
    server->setDefaultBackend(backend);
  server->setOutputDeviceId(outputDevice);
  server->setFormat({sampleRate, channels, blockSize});
}

PH_REGISTRATION {
  PhType<PhAudioSettings>("AudioSettings")
      .module("Audio")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Audio")
      .property("backend", &PhAudioSettings::backend)
      .meta(PhMeta::Description,
            "Device layer to use. Empty keeps the builtin one.")
      .property("outputDevice", &PhAudioSettings::outputDevice)
      .meta(PhMeta::Widget, "audioOutputDevice")
      .meta(PhMeta::Description,
            "Output device, as an id from AudioServer.getOutputDevices. Empty "
            "follows the system default, and so does a device that is not "
            "attached.")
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
