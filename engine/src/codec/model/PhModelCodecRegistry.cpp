#include "PhModelCodecRegistry.hpp"
#include "impl/PhFbxCodec.hpp"
#include "impl/PhGltfCodec.hpp"
#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include <vector>

struct PhModelCodecRegistry::Impl {
  std::vector<std::shared_ptr<PhModelCodecInterface>> codecs;
  mutable std::shared_mutex mutex;
};

PhModelCodecRegistry *PhModelCodecRegistry::_instance = nullptr;

PhModelCodecRegistry::PhModelCodecRegistry() : _impl(std::make_unique<Impl>()) {
  _instance = this;
}

PhModelCodecRegistry::~PhModelCodecRegistry() {
  _instance = nullptr;
}

bool PhModelCodecRegistry::initialize() {
  registerCodec(std::make_shared<PhGltfCodec>());
  registerCodec(std::make_shared<PhFbxCodec>());
  return true;
}

void PhModelCodecRegistry::finalize() {
  std::unique_lock lock(_impl->mutex);
  _impl->codecs.clear();
}

void PhModelCodecRegistry::registerCodec(
    std::shared_ptr<PhModelCodecInterface> codec) {
  std::unique_lock lock(_impl->mutex);
  _impl->codecs.push_back(std::move(codec));
}

void PhModelCodecRegistry::unregisterCodec(const char *name) {
  std::unique_lock lock(_impl->mutex);
  auto it = std::remove_if(_impl->codecs.begin(), _impl->codecs.end(),
                           [name](const auto &c) { return c->name() == name; });
  _impl->codecs.erase(it, _impl->codecs.end());
}

PhModelCodecInterface *PhModelCodecRegistry::findCodec(const char *ext) const {
  std::shared_lock lock(_impl->mutex);
  for (auto it = _impl->codecs.rbegin(); it != _impl->codecs.rend(); ++it) {
    if ((*it)->canDecode(ext)) {
      return it->get();
    }
  }
  return nullptr;
}
