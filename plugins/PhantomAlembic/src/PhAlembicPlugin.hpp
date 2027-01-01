#pragma once

#include <plugin/PhPlugin.hpp>

// PhantomAlembic: models that move from .abc files. Mapping the module
// registers PhAlembicCodec, which the engine finds by itself (Ph3dCodecs);
// nothing is left to do.
class PhAlembicPlugin : public PhPlugin {
public:
  bool initialize() override { return true; }
  void finalize() override {}
};
