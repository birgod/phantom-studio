#include "PhImageCodecServer.hpp"
#include "codecs/PhJpegCodec.hpp"
#include "codecs/PhPngCodec.hpp"
#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include <vector>

struct PhImageCodecServer::Impl {
  std::vector<std::shared_ptr<PhImageCodecInterface>> codecs;
  mutable std::shared_mutex mutex;
};

PhImageCodecServer::PhImageCodecServer() : _impl(std::make_unique<Impl>()) {}

PhImageCodecServer::~PhImageCodecServer() = default;

bool PhImageCodecServer::initialize() {
  registerCodec(std::make_shared<PhJpegCodec>());
  registerCodec(std::make_shared<PhPngCodec>());
  return true;
}

void PhImageCodecServer::finalize() {
  std::unique_lock lock(_impl->mutex);
  _impl->codecs.clear();
}

void PhImageCodecServer::registerCodec(
    std::shared_ptr<PhImageCodecInterface> codec) {
  std::unique_lock lock(_impl->mutex);
  _impl->codecs.push_back(std::move(codec));
}

void PhImageCodecServer::unregisterCodec(const char *name) {
  std::unique_lock lock(_impl->mutex);
  auto it = std::remove_if(_impl->codecs.begin(), _impl->codecs.end(),
                           [name](const auto &c) { return c->name() == name; });
  _impl->codecs.erase(it, _impl->codecs.end());
}

PhImageCodecInterface *PhImageCodecServer::findCodec(const uint8_t *header,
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
