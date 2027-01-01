#include "audio/device/PhAudioSettings.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>

void PhAudioSettings::applied() {
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  if (!server)
    return;

  // Each setter reopens the device only when its own value actually changed,
  // so editing one field costs one reopen rather than two.
  server->setOutputDeviceId(outputDevice);
  server->setFormat({sampleRate, channels, blockSize});
  server->setOutputDevices(outputs);
  server->setInputDevices(inputs);
}

std::string PhAudioSettings::inputDevice(const std::string &input) {
  auto *machine = PhSettingsServer::section<PhAudioSettings>();
  if (!machine)
    return {};
  for (const auto &binding : machine->inputs)
    if (binding.input == input)
      return binding.device;
  return {};
}

void PhAudioSettings::setInputDevice(const std::string &input,
                                     const std::string &device) {
  auto *machine = PhSettingsServer::section<PhAudioSettings>();
  if (!machine || input.empty() || inputDevice(input) == device)
    return;
  auto found = std::find_if(machine->inputs.begin(), machine->inputs.end(),
                            [&](const PhAudioInputBinding &binding) {
                              return binding.input == input;
                            });
  // Nothing said is the default device, so saying "the default" is taking
  // back what was said.
  if (device.empty())
    machine->inputs.erase(found);
  else if (found == machine->inputs.end())
    machine->inputs.push_back({input, device});
  else
    found->device = device;
  auto *settings = PhEngine::instance().findSubsystem<PhSettingsServer>();
  if (!settings) {
    machine->applied();
    return;
  }
  settings->notifyChanged(PhTypeRegistry::getType<PhAudioSettings>(), "inputs");
  settings->saveScope(PhSettingsScope::User);
}

PH_REGISTRATION {
  PhType<PhAudioOutputBinding>("AudioOutputBinding")
      .module("Audio")
      .constructor<>()
      .property("output", &PhAudioOutputBinding::output)
      .property("device", &PhAudioOutputBinding::device)
      .meta(PhMeta::Description,
            "A device id from AudioServer.outputDevices. Empty leaves the "
            "output unopened on this machine.");

  PhType<PhAudioInputBinding>("AudioInputBinding")
      .module("Audio")
      .constructor<>()
      .property("input", &PhAudioInputBinding::input)
      .property("device", &PhAudioInputBinding::device)
      .meta(PhMeta::Description,
            "A device id from AudioServer.inputDevices. Empty is the "
            "default recording device.");

  PhType<PhAudioSettings>("AudioSettings")
      .module("Audio")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Audio")
      .typeMeta(PhMeta::SettingsTitle, "Devices")
      .property("outputDevice", &PhAudioSettings::outputDevice)
      .meta(PhMeta::Widget, "audioOutputDevice")
      .meta(PhMeta::Description,
            "Output device, as an id from AudioServer.outputDevices. Empty "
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
