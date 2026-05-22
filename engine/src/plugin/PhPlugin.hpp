#pragma once

class PhPlugin {
public:
  PhPlugin() = default;
  virtual ~PhPlugin() = default;

  virtual bool initialize() = 0;
  virtual void finalize() = 0;
};

#define PH_REGISTER_PLUGIN(ClassName)                                          \
  PH_PLUGIN_EXPORT PhPlugin *createPlugin() {                         \
    return new ClassName();                                                    \
  }                                                                            \
  PH_PLUGIN_EXPORT void destroyPlugin(PhPlugin *plugin) {             \
    delete plugin;                                                             \
  }
