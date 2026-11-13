#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>

// DDS topics as graph nodes (PhDdsNodes.hpp), through Fast DDS.
class PhDdsPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhDdsPlugin)
