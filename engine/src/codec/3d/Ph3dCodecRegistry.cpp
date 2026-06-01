#include "Ph3dCodecRegistry.hpp"
#include "impl/PhFbxCodec.hpp"
#include "impl/PhGltfCodec.hpp"
#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include <vector>

struct Ph3dCodecRegistry::Impl {
  std::vector<std::shared_ptr<Ph3dCodecInterface>> codecs;
  mutable std::shared_mutex mutex;
};

Ph3dCodecRegistry::Ph3dCodecRegistry() : _impl(std::make_unique<Impl>()) {
  registerCodec(std::make_shared<PhGltfCodec>());
  registerCodec(std::make_shared<PhFbxCodec>());
}

Ph3dCodecRegistry::~Ph3dCodecRegistry() = default;

Ph3dCodecRegistry &Ph3dCodecRegistry::getInstance() {
  static auto *instance = new Ph3dCodecRegistry();
  return *instance;
}

void Ph3dCodecRegistry::registerCodec(
    std::shared_ptr<Ph3dCodecInterface> codec) {
  std::unique_lock lock(_impl->mutex);
  _impl->codecs.push_back(std::move(codec));
}

void Ph3dCodecRegistry::unregisterCodec(const char *name) {
  std::unique_lock lock(_impl->mutex);
  auto it = std::remove_if(_impl->codecs.begin(), _impl->codecs.end(),
                           [name](const auto &c) { return c->name() == name; });
  _impl->codecs.erase(it, _impl->codecs.end());
}

Ph3dCodecInterface *Ph3dCodecRegistry::findCodec(const char *ext) const {
  std::shared_lock lock(_impl->mutex);
  for (auto it = _impl->codecs.rbegin(); it != _impl->codecs.rend(); ++it) {
    if ((*it)->canDecode(ext)) {
      return it->get();
    }
  }
  return nullptr;
}
