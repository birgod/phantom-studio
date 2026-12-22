#include "PhDmxReceiveNode.hpp"

#include <core/PhRef.hpp>
#include <graph/PhGraphPort.hpp>
#include <ml/PhTensor.hpp>
#include <reflection/PhReflection.hpp>
#include "PhDmxInputResource.hpp"

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace {
// 512 universes.
constexpr int kMostValues = 512 * kPhDmxChannels;
} // namespace

PhDmxReceiveNode::PhDmxReceiveNode() : PhSensorNode(PhDmxFrame::kKind) {
  setName("DMX Receive");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("value", "number");
  addOutput("values", "tensor");
  addOutput("live", "bool");
  addExecOutput("changed");
}

void PhDmxReceiveNode::setAddress(int address) {
  address = std::clamp(address, 1, kPhDmxChannels);
  if (_address == address)
    return;
  _address = address;
  notifyPropertyChanged("address");
}

void PhDmxReceiveNode::setCount(int count) {
  count = std::clamp(count, 1, kMostValues);
  if (_count == count)
    return;
  _count = count;
  notifyPropertyChanged("count");
}

void PhDmxReceiveNode::setFine(bool fine) {
  if (_fine == fine)
    return;
  _fine = fine;
  notifyPropertyChanged("fine");
}

void PhDmxReceiveNode::setChannelsPerUniverse(int channels) {
  channels = std::clamp(channels, 1, kPhDmxChannels);
  if (_perUniverse == channels)
    return;
  _perUniverse = channels;
  notifyPropertyChanged("channelsPerUniverse");
}

void PhDmxReceiveNode::onStart() {
  PhSensorNode::onStart();
  _values.clear();
  _heard = false;
}

std::vector<uint8_t> PhDmxReceiveNode::read(size_t channels, bool &live,
                                            bool &heard) const {
  std::vector<uint8_t> out(channels, 0);
  auto sensor = current<PhDmxSensor>();
  auto frame = sensor ? sensor->latest() : nullptr;
  live = frame && frame->live;
  heard = frame != nullptr;
  const auto device = this->device();
  if (!sensor || !device)
    return out;
  int first = _address - 1;
  // By its name, as one that was not heard yet has no frame to say its number.
  int universe = 0;
  for (const auto &each : device->sensors())
    if (each == sensor)
      universe =
          std::atoi(each->name().substr(each->name().rfind(' ')).c_str());
  for (size_t at = 0; at < channels; first = 0) {
    const size_t room = static_cast<size_t>(std::max(_perUniverse - first, 0));
    const size_t part = std::min(room, channels - at);
    if (frame) {
      heard = true;
      std::copy_n(frame->levels.begin() + first, part,
                  out.begin() + static_cast<ptrdiff_t>(at));
    }
    at += part;
    if (at >= channels)
      break;
    sensor =
        device->find<PhDmxSensor>(PhDmxInputResource::sensorNameOf(++universe));
    if (!sensor)
      break; // the asset listens to no more
    frame = sensor->latest();
  }
  return out;
}

void PhDmxReceiveNode::process() {
  const auto count = static_cast<size_t>(_count);
  bool live = false;
  bool heard = false;
  const auto channels = read(_fine ? count * 2 : count, live, heard);
  std::vector<float> values(count);
  for (size_t i = 0; i < count; ++i)
    values[i] =
        _fine ? static_cast<float>(channels[i * 2] << 8 | channels[i * 2 + 1]) /
                    65535.0f
              : static_cast<float>(channels[i]) / 255.0f;
  // The first that is heard is a change too, whatever it is.
  const bool changed = heard && (!_heard || values != _values);
  _heard = heard;
  if (values != _values) {
    _values = std::move(values);
    findOutput("value")->setValue(PhVariant(_values.front()));
    findOutput("values")->setValue(PhVariant(
        PhTensor::fromFloats({static_cast<int64_t>(count)}, _values.data())));
  }
  findOutput("live")->setValue(PhVariant(live));
  if (changed)
    trigger("changed");
}

PH_REGISTRATION {
  using N = PhDmxReceiveNode;
  PhType<N>("DmxReceiveNode")
      .module("DMX")
      .constructor<>()
      .base<PhSensorNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "DMX Receive")
      .property("address", &N::address, &N::setAddress)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kPhDmxChannels)
      .meta(PhMeta::Description, "The channel of the first value, from 1.")
      .property("count", &N::count, &N::setCount)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kMostValues)
      .meta(PhMeta::Description,
            "How many values. Past the end of the universe they go on in the "
            "next, which the asset listens to as well.")
      .property("fine", &N::fine, &N::setFine)
      .meta(PhMeta::Description,
            "Two channels a value, coarse then fine (16 bits).")
      .property("channelsPerUniverse", &N::channelsPerUniverse,
                &N::setChannelsPerUniverse)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kPhDmxChannels)
      .meta(PhMeta::Description,
            "How many channels of a universe are used before going on in the "
            "next: 510 when the sender keeps RGB pixels together.");
}
