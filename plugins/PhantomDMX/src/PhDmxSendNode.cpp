#include "PhDmxSendNode.hpp"

#include <core/PhImage.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhNumericValue.hpp>
#include <ml/PhTensor.hpp>
#include <ml/PhTensorOps.hpp>
#include <reflection/PhReflection.hpp>
#include "PhDmxOutputResource.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

uint8_t byteOf(double level) {
  return std::isnan(level) ? uint8_t{0}
                           : static_cast<uint8_t>(std::lround(
                                 std::clamp(level, 0.0, 1.0) * 255.0));
}

template <typename T>
std::vector<uint8_t> bytesOf(const T *values, int64_t count) {
  std::vector<uint8_t> out(static_cast<size_t>(count));
  std::transform(values, values + count, out.begin(),
                 [](T v) { return byteOf(static_cast<double>(v)); });
  return out;
}

std::vector<uint8_t> bytesOf(const PhTensor &tensor) {
  if (!tensor.isValid())
    return {};
  const int64_t count = tensor.elementCount();
  if (const float *f = tensor.floatData())
    return bytesOf(f, count);
  if (const double *d = tensor.doubleData())
    return bytesOf(d, count);
  if (tensor.dtype() == PhTensorDType::UInt8)
    return {tensor.data(), tensor.data() + count};
  return {};
}

std::vector<uint8_t> bytesOf(const PhVariant &value) {
  if (!value.isValid())
    return {};
  if (const auto tensor = value.getAs<PhTensor>())
    return bytesOf(*tensor);
  if (const auto image = value.getAs<PhImage>()) {
    PhTensorOps::ImageToTensorParams pixels;
    pixels.layout = PhTensorLayout::NHWC;
    const auto tensor = PhTensorOps::imageToTensor(*image, pixels);
    return tensor ? bytesOf(*tensor) : std::vector<uint8_t>{};
  }
  const auto numbers = PhNumericValue::from(value);
  return numbers ? bytesOf(numbers->numbers.data(),
                           static_cast<int64_t>(numbers->count()))
                 : std::vector<uint8_t>{};
}

} // namespace

PhDmxSendNode::PhDmxSendNode() {
  setName("DMX Send");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("values");
  addOutput("channels", "number");
  addOutput("lastUniverse", "number");
}

PhDmxSendNode::~PhDmxSendNode() = default;

PhRef<PhDmxOutputResource> PhDmxSendNode::device() const { return _device; }

void PhDmxSendNode::setDevice(PhRef<PhDmxOutputResource> device) {
  if (_device.shared() == device.shared())
    return;
  clear();
  _device = device.shared();
  notifyPropertyChanged("device");
}

void PhDmxSendNode::setUniverse(int universe) {
  universe = std::clamp(universe, 0, 63999);
  if (_universe == universe)
    return;
  clear();
  _universe = universe;
  notifyPropertyChanged("universe");
}

void PhDmxSendNode::setAddress(int address) {
  address = std::clamp(address, 1, kPhDmxChannels);
  if (_address == address)
    return;
  clear();
  _address = address;
  notifyPropertyChanged("address");
}

void PhDmxSendNode::setChannelsPerUniverse(int channels) {
  channels = std::clamp(channels, 1, kPhDmxChannels);
  if (_perUniverse == channels)
    return;
  clear();
  _perUniverse = channels;
  notifyPropertyChanged("channelsPerUniverse");
}

void PhDmxSendNode::clear() {
  if (auto *device = _device.get())
    for (const Block &block : _blocks)
      device->clear(block.universe, block.address, block.count);
  _blocks.clear();
  _sent.clear();
}

void PhDmxSendNode::onStop() {
  // The last look is the device's to keep, when it is told to.
  if (auto *device = _device.get();
      device && device->onStop() == PhDmxOnStop::Hold) {
    _blocks.clear();
    _sent.clear();
    return;
  }
  clear();
}

void PhDmxSendNode::process() {
  auto *device = _device.get();
  std::vector<uint8_t> levels = bytesOf(findInput("values")->value());
  if (device && levels != _sent) {
    const std::vector<Block> before = std::exchange(_blocks, {});
    int universe = _universe;
    int address = _address;
    for (size_t at = 0; at < levels.size() && universe <= 63999;
         ++universe, address = 1) {
      const size_t room = static_cast<size_t>(
          std::max(_perUniverse - address + 1, 0)); // none: the next one
      const size_t count = std::min(room, levels.size() - at);
      if (count == 0)
        continue;
      device->write(universe, address,
                    {levels.begin() + static_cast<ptrdiff_t>(at),
                     levels.begin() + static_cast<ptrdiff_t>(at + count)});
      _blocks.push_back({universe, address, static_cast<int>(count)});
      at += count;
    }
    // What fewer values no longer reach, after the new ones: the lights would
    // go dark between the two. Blocks begin where they did.
    for (size_t i = 0; i < before.size(); ++i) {
      const int kept = i < _blocks.size() ? _blocks[i].count : 0;
      if (kept < before[i].count)
        device->clear(before[i].universe, before[i].address + kept,
                      before[i].count - kept);
    }
    _sent = std::move(levels);
  }
  findOutput("channels")->setValue(static_cast<int>(_sent.size()));
  findOutput("lastUniverse")
      ->setValue(_blocks.empty() ? PhVariant()
                                 : PhVariant(_blocks.back().universe));
}

PH_REGISTRATION {
  PhType<PhDmxSendNode>("DmxSendNode")
      .module("DMX")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "DMX Send")
      .property("device", &PhDmxSendNode::device, &PhDmxSendNode::setDevice)
      .meta(PhMeta::Description, "The DMX Output asset to send with.")
      .property("universe", &PhDmxSendNode::universe,
                &PhDmxSendNode::setUniverse)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 63999)
      .meta(PhMeta::Description, "The universe the first value goes to.")
      .property("address", &PhDmxSendNode::address, &PhDmxSendNode::setAddress)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kPhDmxChannels)
      .meta(PhMeta::Description, "The channel the first value goes to, from 1.")
      .property("channelsPerUniverse", &PhDmxSendNode::channelsPerUniverse,
                &PhDmxSendNode::setChannelsPerUniverse)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kPhDmxChannels)
      .meta(PhMeta::Description,
            "How many channels of a universe are filled before going on in the "
            "next. 510 keeps the three channels of an RGB pixel together.");
}
