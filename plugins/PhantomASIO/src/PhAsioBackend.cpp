#include "PhAsioBackend.hpp"

#include <core/PhLog.hpp>
#include "PhAsioHost.hpp"
#include "PhAsioStream.hpp"

#include <algorithm>

namespace {

const char *directionName(PhAudioDirection direction) {
  switch (direction) {
  case PhAudioDirection::Capture:
    return "recording";
  case PhAudioDirection::Duplex:
    return "duplex";
  default:
    return "playback";
  }
}

} // namespace

PhAsioBackend::PhAsioBackend() : _host(std::make_shared<PhAsioHost>()) {}

PhAsioBackend::~PhAsioBackend() = default;

std::vector<PhAudioDeviceInfo>
PhAsioBackend::enumerateDevices(PhAudioDirection direction) const {
  std::vector<PhAudioDeviceInfo> devices;
  std::lock_guard lock(_mutex);
  for (const std::string &name : PhAsioHost::drivers()) {
    PhAudioDeviceInfo info;
    info.id = name;
    info.name = name;
    if (const auto known = _known.find(name); known != _known.end()) {
      info.channels = direction == PhAudioDirection::Capture
                          ? known->second.first
                          : known->second.second;
      if (const auto rate = _rates.find(name); rate != _rates.end())
        info.sampleRate = rate->second;
    }
    devices.push_back(std::move(info));
  }
  return devices;
}

std::unique_ptr<PhAudioDevice>
PhAsioBackend::openDevice(const PhAudioDeviceDesc &desc) {
  // No default: see the class comment.
  if (!desc.callback || desc.deviceId.empty())
    return nullptr;

  std::string error;
  std::unique_ptr<PhAsioDriver> driver = _host->load(desc.deviceId, &error);
  std::unique_ptr<PhAsioStream> stream =
      driver ? PhAsioStream::open(std::move(driver), desc, &error) : nullptr;
  if (!stream) {
    PH_LOG_WARN("PhantomASIO: {} on \"{}\" did not open: {}",
                directionName(desc.direction), desc.deviceId, error);
    return nullptr;
  }

  const int inputs = stream->inputChannels();
  const int outputs = desc.direction == PhAudioDirection::Capture
                          ? 0
                          : stream->format().channels;
  {
    std::lock_guard lock(_mutex);
    auto &known = _known[desc.deviceId];
    known.first = std::max(known.first, inputs);
    known.second = std::max(known.second, outputs);
    _rates[desc.deviceId] = stream->format().sampleRate;
  }
  PH_LOG_INFO("PhantomASIO: {} on \"{}\" {}Hz, {} out, {} in, {} frames",
              directionName(desc.direction), stream->name(),
              stream->format().sampleRate, outputs, inputs,
              stream->format().blockSize);
  return stream;
}

bool PhAsioBackend::showControlPanel(const std::string &deviceId) {
  return _host->showControlPanel(deviceId);
}
