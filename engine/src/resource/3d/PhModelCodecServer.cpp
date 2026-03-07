#include "PhModelCodecServer.hpp"
#include "codecs/PhFbxCodec.hpp"
#include "codecs/PhGltfCodec.hpp"
#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include <vector>

struct PhModelCodecServer::Impl {
  std::vector<std::shared_ptr<PhModelCodecInterface>> codecs;
  mutable std::shared_mutex mutex;
};

PhModelCodecServer::PhModelCodecServer() : _impl(std::make_unique<Impl>()) {}

PhModelCodecServer::~PhModelCodecServer() = default;

bool PhModelCodecServer::initialize() {
  registerCodec(std::make_shared<PhGltfCodec>());
  registerCodec(std::make_shared<PhFbxCodec>());
  return true;
}

void PhModelCodecServer::finalize() {
  std::unique_lock lock(_impl->mutex);
  _impl->codecs.clear();
}

void PhModelCodecServer::registerCodec(
    std::shared_ptr<PhModelCodecInterface> codec) {
  std::unique_lock lock(_impl->mutex);
  _impl->codecs.push_back(std::move(codec));
}

void PhModelCodecServer::unregisterCodec(const char *name) {
  std::unique_lock lock(_impl->mutex);
  auto it = std::remove_if(_impl->codecs.begin(), _impl->codecs.end(),
                           [name](const auto &c) { return c->name() == name; });
  _impl->codecs.erase(it, _impl->codecs.end());
}

PhModelCodecInterface *PhModelCodecServer::findCodec(const char *ext) const {
  std::shared_lock lock(_impl->mutex);
  for (auto it = _impl->codecs.rbegin(); it != _impl->codecs.rend(); ++it) {
    if ((*it)->canDecode(ext)) {
      return it->get();
    }
  }
  return nullptr;
}
