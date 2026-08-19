#include "PhAjaOutputResource.hpp"
#include "PhAjaApi.hpp"
#include "PhAjaOutputTarget.hpp"

#include <PhReflection.hpp>

#include <algorithm>

PhAjaOutputResource::PhAjaOutputResource() = default;
PhAjaOutputResource::~PhAjaOutputResource() = default;

std::unique_ptr<PhOutputTarget>
PhAjaOutputResource::createTarget(const PhOutputBinding &binding) {
  return std::make_unique<PhAjaOutputTarget>(binding.deviceId, _channel,
                                             _resolution.x(), _resolution.y());
}

void PhAjaOutputResource::setResolution(const PhVector2i &resolution) {
  if (_resolution == resolution)
    return;
  _resolution = resolution;
  invalidateTarget();
}

void PhAjaOutputResource::setChannel(int channel) {
  channel = std::clamp(channel, 0, static_cast<int>(NTV2_MAX_NUM_CHANNELS) - 1);
  if (_channel == channel)
    return;
  _channel = channel;
  invalidateTarget();
}

PH_REGISTRATION {
  PhType<PhAjaOutputResource>("AjaOutputResource")
      .module("AJANTV2")
      .constructor<>()
      .base_class<PhOutputResource>()
      .type_meta(PhMeta::AssetIcon, "device-tv-old")
      .type_meta(PhMeta::AssetColor, "#d52b1e")
      .property("resolution", &PhAjaOutputResource::getResolution,
                &PhAjaOutputResource::setResolution)
      .property("channel", &PhAjaOutputResource::getChannel,
                &PhAjaOutputResource::setChannel)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, static_cast<int>(NTV2_MAX_NUM_CHANNELS) - 1);
}
