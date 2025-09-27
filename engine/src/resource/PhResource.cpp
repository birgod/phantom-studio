#include "PhResource.hpp"
#include "PhReflection.hpp"

struct PhResource::Impl {
  std::string path;
  bool loaded = false;
  size_t size = 0;

  // Future expansion: resource data
  // std::vector<uint8_t> data;
  // ResourceType type = ResourceType::Unknown;
  // std::chrono::system_clock::time_point loadTime;
};

// --- Constructor & Destructor ---
PhResource::PhResource() : PhObject(), _impl(std::make_unique<Impl>()) {}

PhResource::~PhResource() = default;

// --- Move Constructor ---
PhResource::PhResource(PhResource &&) noexcept = default;

// --- Move Assignment ---
PhResource &PhResource::operator=(PhResource &&) noexcept = default;

// --- Resource Management ---
void PhResource::setPath(const std::string &path) { _impl->path = path; }

const std::string &PhResource::getPath() const { return _impl->path; }

bool PhResource::isLoaded() const { return _impl->loaded; }

void PhResource::setLoaded(bool loaded) { _impl->loaded = loaded; }

size_t PhResource::getSize() const { return _impl->size; }

void PhResource::setSize(size_t size) { _impl->size = size; }

// --- Registration ---
PH_REGISTRATION {
  PhType<PhResource>("PhResource")
      .constructor<>()
      .base_class<PhObject>()
      .property("path", &PhResource::getPath, &PhResource::setPath)
      .property("loaded", &PhResource::isLoaded, &PhResource::setLoaded)
      .property("size", &PhResource::getSize, &PhResource::setSize);
}
