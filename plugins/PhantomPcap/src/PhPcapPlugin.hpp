#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// Network traffic recorded to capture files (PhPcapRecorderNode.hpp), a graph's
// messages written to them (PhPcapWriteNode.hpp), and captures played back onto
// the network (PhPcapPlayerNode.hpp).
class PhPcapPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhPcapPlugin)
