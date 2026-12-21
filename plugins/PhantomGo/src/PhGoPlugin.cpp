#include <plugin/PhPlugin.hpp>

// Go scripting. PhGoLibrary loads what a project's scripts compile to; the
// language that compiles them is not here yet.
class PhGoPlugin : public PhPlugin {
public:
  bool initialize() override { return true; }
  void finalize() override {}
};

PH_REGISTER_PLUGIN(PhGoPlugin)
