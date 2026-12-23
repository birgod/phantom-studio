#pragma once

#include <core/PhRef.hpp>
#include <graph/PhGraphNode.hpp>

#include <cstdint>
#include <string>
#include <vector>

class PhDmxOutputResource;

// Many DMX levels at once, without naming them: pixels on LED strips and
// walls, or a tensor worked out elsewhere. `values` fills the channels from
// `address` of `universe` on, and goes on in the next universe where one is
// full:
//   an image   red, green and blue of each pixel, row by row from the top left
//   a tensor   its elements in order: 0 to 1, or bytes as they are
//   channels, a list, a vector   each number one channel, 0 to 1
//   a number   one channel, 0 to 1
// `channelsPerUniverse` is where a universe counts as full: LED controllers
// commonly take 510, 170 whole pixels.
//
// A single light is better listed as a fixture of the device, and commanded
// with an Actuator node.
class PhDmxSendNode : public PhGraphNode {
public:
  PhDmxSendNode();
  ~PhDmxSendNode() override;

  PhRef<PhDmxOutputResource> device() const;
  void setDevice(PhRef<PhDmxOutputResource> device);

  int universe() const { return _universe; }
  void setUniverse(int universe);
  int address() const { return _address; }
  void setAddress(int address);
  int channelsPerUniverse() const { return _perUniverse; }
  void setChannelsPerUniverse(int channels);

  void process() override;
  void onStop() override;

private:
  // Takes back what it wrote.
  void clear();

  PhRef<PhDmxOutputResource> _device;
  int _universe = 1;
  int _address = 1;
  int _perUniverse = 512;

  // What the device holds of it, and from where.
  struct Block {
    int universe = 0;
    int address = 0;
    int count = 0;
  };
  std::vector<Block> _blocks;
  std::vector<uint8_t> _sent;
};
