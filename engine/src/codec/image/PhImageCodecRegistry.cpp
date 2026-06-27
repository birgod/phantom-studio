#include "PhImageCodecRegistry.hpp"
#include "impl/PhJpegCodec.hpp"
#include "impl/PhPngCodec.hpp"
#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include <vector>

struct PhImageCodecRegistry::Impl {
  std::vector<std::shared_ptr<PhImageCodecInterface>> codecs;
  mutable std::shared_mutex mutex;
};

PhImageCodecRegistry::PhImageCodecRegistry() : _impl(std::make_unique<Impl>()) {
  registerCodec(std::make_shared<PhJpegCodec>());
  registerCodec(std::make_shared<PhPngCodec>());
}

PhImageCodecRegistry::~PhImageCodecRegistry() = default;

PhImageCodecRegistry &PhImageCodecRegistry::getInstance() {
  static auto *instance = new PhImageCodecRegistry();
  return *instance;
}

void PhImageCodecRegistry::registerCodec(
    std::shared_ptr<PhImageCodecInterface> codec) {
  std::unique_lock lock(_impl->mutex);
  _impl->codecs.push_back(std::move(codec));
}

void PhImageCodecRegistry::unregisterCodec(const char *name) {
  std::unique_lock lock(_impl->mutex);
  auto it = std::remove_if(_impl->codecs.begin(), _impl->codecs.end(),
                           [name](const auto &c) { return c->name() == name; });
  _impl->codecs.erase(it, _impl->codecs.end());
}

PhImageCodecInterface *PhImageCodecRegistry::findCodec(const uint8_t *header,
                                                       size_t headerSize,
                                                       const char *ext) const {
  std::shared_lock lock(_impl->mutex);
  for (auto it = _impl->codecs.rbegin(); it != _impl->codecs.rend(); ++it) {
    if ((*it)->canDecode(header, headerSize, ext)) {
      return it->get();
    }
  }
  return nullptr;
}

PhImageCodecInterface *
PhImageCodecRegistry::findEncoder(const char *ext) const {
  std::shared_lock lock(_impl->mutex);
  for (auto it = _impl->codecs.rbegin(); it != _impl->codecs.rend(); ++it) {
    if ((*it)->canEncode(ext)) {
      return it->get();
    }
  }
  return nullptr;
}
