#pragma once

#include <graph/nodes/device/PhSensorNode.hpp>

#include <cstdint>
#include <vector>

// Channels of a universe a DMX Input asset receives, from `address` on, as
// values from 0 to 1. The universe is chosen as the device's sensor; the values
// run on into the next ones, as a DMX Send node's do.
//   value    the first
//   values   all of them, a tensor of `count`
//   live     whether somebody sends the universe
//   changed  fires on a step in which one is another
// Before anything was heard they are 0.
class PhDmxReceiveNode : public PhSensorNode {
public:
  PhDmxReceiveNode();

  int address() const { return _address; }
  void setAddress(int address);
  int count() const { return _count; }
  void setCount(int count);
  // Two channels a value, coarse then fine.
  bool fine() const { return _fine; }
  void setFine(bool fine);
  int channelsPerUniverse() const { return _perUniverse; }
  void setChannelsPerUniverse(int channels);

  void onStart() override;
  void process() override;

private:
  // What is there now; `heard` when any of it was ever sent.
  std::vector<uint8_t> read(size_t channels, bool &live, bool &heard) const;

  int _address = 1;
  int _count = 1;
  bool _fine = false;
  int _perUniverse = 512;
  std::vector<float> _values;
  bool _heard = false;
};
