#include "PhPointCloudCodecRegistry.hpp"
#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include <vector>

struct PhPointCloudCodecRegistry::Impl {
  std::vector<std::shared_ptr<PhPointCloudCodecInterface>> codecs;
  mutable std::shared_mutex mutex;
};

PhPointCloudCodecRegistry::PhPointCloudCodecRegistry()
    : _impl(std::make_unique<Impl>()) {}

PhPointCloudCodecRegistry::~PhPointCloudCodecRegistry() = default;

PhPointCloudCodecRegistry &PhPointCloudCodecRegistry::getInstance() {
  static auto *instance = new PhPointCloudCodecRegistry();
  return *instance;
}

void PhPointCloudCodecRegistry::registerCodec(
    std::shared_ptr<PhPointCloudCodecInterface> codec) {
  if (!codec) {
    return;
  }
  std::unique_lock lock(_impl->mutex);
  _impl->codecs.push_back(std::move(codec));
}

void PhPointCloudCodecRegistry::unregisterCodec(const char *name) {
  if (!name) {
    return;
  }
  std::unique_lock lock(_impl->mutex);
  auto it = std::remove_if(_impl->codecs.begin(), _impl->codecs.end(),
                           [name](const auto &c) { return c->name() == name; });
  _impl->codecs.erase(it, _impl->codecs.end());
}

PhPointCloudCodecInterface *
PhPointCloudCodecRegistry::findDecoder(const char *ext) const {
  std::shared_lock lock(_impl->mutex);
  for (auto it = _impl->codecs.rbegin(); it != _impl->codecs.rend(); ++it) {
    if ((*it)->canDecode(ext)) {
      return it->get();
    }
  }
  return nullptr;
}

PhPointCloudCodecInterface *
PhPointCloudCodecRegistry::findEncoder(const char *ext) const {
  std::shared_lock lock(_impl->mutex);
  for (auto it = _impl->codecs.rbegin(); it != _impl->codecs.rend(); ++it) {
    if ((*it)->canEncode(ext)) {
      return it->get();
    }
  }
  return nullptr;
}
