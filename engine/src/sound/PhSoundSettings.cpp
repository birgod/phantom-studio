#include "PhSoundSettings.hpp"
#include "PhEngine.hpp"
#include "PhReflection.hpp"
#include "PhSoundServer.hpp"

void PhSoundSettings::applied() {
  auto *server = PhEngine::getInstance().getSubsystem<PhSoundServer>();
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
  PhType<PhSoundSettings>("SoundSettings")
      .module("Sound")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Sound")
      .property("backend", &PhSoundSettings::backend)
      .meta(PhMeta::Description,
            "Device layer to use. Empty keeps the builtin one.")
      .property("outputDevice", &PhSoundSettings::outputDevice)
      .meta(PhMeta::Description,
            "Output device id. Empty follows the system default.")
      .property("sampleRate", &PhSoundSettings::sampleRate)
      .property("channels", &PhSoundSettings::channels)
      .meta(
          PhMeta::Description,
          "Channels to open the device with. Sources are mixed at this count.")
      .property("blockSize", &PhSoundSettings::blockSize)
      .meta(PhMeta::Description,
            "Frames per callback. 0 lets the backend choose; smaller is lower "
            "latency and more risk of dropouts.");
}
