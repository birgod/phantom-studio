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

Ph3dCodecRegistry *Ph3dCodecRegistry::_instance = nullptr;

Ph3dCodecRegistry::Ph3dCodecRegistry() : _impl(std::make_unique<Impl>()) {
  _instance = this;
}

Ph3dCodecRegistry::~Ph3dCodecRegistry() { _instance = nullptr; }

bool Ph3dCodecRegistry::initialize() {
  registerCodec(std::make_shared<PhGltfCodec>());
  registerCodec(std::make_shared<PhFbxCodec>());
  return true;
}

void Ph3dCodecRegistry::finalize() {
  std::unique_lock lock(_impl->mutex);
  _impl->codecs.clear();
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
