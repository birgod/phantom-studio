#include "PhSceneContainer3dCodecRegistry.hpp"
#include "impl/PhFbxCodec.hpp"
#include "impl/PhGltfCodec.hpp"
#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include <vector>

struct PhSceneContainer3dCodecRegistry::Impl {
  std::vector<std::shared_ptr<PhSceneContainer3dCodecInterface>> codecs;
  mutable std::shared_mutex mutex;
};

PhSceneContainer3dCodecRegistry *PhSceneContainer3dCodecRegistry::_instance =
    nullptr;

PhSceneContainer3dCodecRegistry::PhSceneContainer3dCodecRegistry()
    : _impl(std::make_unique<Impl>()) {
  _instance = this;
}

PhSceneContainer3dCodecRegistry::~PhSceneContainer3dCodecRegistry() {
  _instance = nullptr;
}

bool PhSceneContainer3dCodecRegistry::initialize() {
  registerCodec(std::make_shared<PhGltfCodec>());
  registerCodec(std::make_shared<PhFbxCodec>());
  return true;
}

void PhSceneContainer3dCodecRegistry::finalize() {
  std::unique_lock lock(_impl->mutex);
  _impl->codecs.clear();
}

void PhSceneContainer3dCodecRegistry::registerCodec(
    std::shared_ptr<PhSceneContainer3dCodecInterface> codec) {
  std::unique_lock lock(_impl->mutex);
  _impl->codecs.push_back(std::move(codec));
}

void PhSceneContainer3dCodecRegistry::unregisterCodec(const char *name) {
  std::unique_lock lock(_impl->mutex);
  auto it = std::remove_if(_impl->codecs.begin(), _impl->codecs.end(),
                           [name](const auto &c) { return c->name() == name; });
  _impl->codecs.erase(it, _impl->codecs.end());
}

PhSceneContainer3dCodecInterface *
PhSceneContainer3dCodecRegistry::findCodec(const char *ext) const {
  std::shared_lock lock(_impl->mutex);
  for (auto it = _impl->codecs.rbegin(); it != _impl->codecs.rend(); ++it) {
    if ((*it)->canDecode(ext)) {
      return it->get();
    }
  }
  return nullptr;
}
