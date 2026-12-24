#pragma once

#include <plugin/PhPlugin.hpp>

// PhantomOpenImageIO: picture formats through OpenImageIO. Mapping the module
// registers PhOpenImageIOCodec, which whatever reads pictures then finds by
// itself (PhCodecRegistry); what is left to do is to stop the library's threads
// before the module goes.
class PhOpenImageIOPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};
