#include "PhBaseClassInfo.hpp"
#include "PhTypeInfo.hpp"
#include <utility>

struct PhBaseClassInfo::Impl {
  PhTypeInfo *type = nullptr;
  std::function<void *(void *)> castFunc;
  size_t offset = 0;
};

// --- Constructors & Destructor ---
PhBaseClassInfo::PhBaseClassInfo() : _impl(std::make_unique<Impl>()) {}

PhBaseClassInfo::~PhBaseClassInfo() = default;

// Move constructor
PhBaseClassInfo::PhBaseClassInfo(PhBaseClassInfo &&) noexcept = default;

// Move assignment
PhBaseClassInfo &
PhBaseClassInfo::operator=(PhBaseClassInfo &&) noexcept = default;

// Copy constructor
PhBaseClassInfo::PhBaseClassInfo(const PhBaseClassInfo &other)
    : _impl(other._impl ? std::make_unique<Impl>(*other._impl) : nullptr) {}

// Copy assignment
PhBaseClassInfo &PhBaseClassInfo::operator=(const PhBaseClassInfo &other) {
  if (this != &other) {
    if (other._impl) {
      _impl = std::make_unique<Impl>(*other._impl);
    } else {
      _impl.reset();
    }
  }
  return *this;
}

// --- Type Access ---
PhTypeInfo *PhBaseClassInfo::getType() const {
  return _impl ? _impl->type : nullptr;
}

void PhBaseClassInfo::setType(PhTypeInfo *type) {
  if (_impl) {
    _impl->type = type;
  }
}

// --- Cast Function ---
void PhBaseClassInfo::setCastFunction(std::function<void *(void *)> func) {
  if (_impl) {
    _impl->castFunc = std::move(func);
  }
}

std::function<void *(void *)> PhBaseClassInfo::getCastFunction() const {
  return _impl ? _impl->castFunc : std::function<void *(void *)>{};
}

// --- Offset ---
size_t PhBaseClassInfo::getOffset() const { return _impl ? _impl->offset : 0; }

void PhBaseClassInfo::setOffset(size_t offset) {
  if (_impl) {
    _impl->offset = offset;
  }
}

// --- Validation ---
bool PhBaseClassInfo::isValid() const noexcept {
  return _impl && _impl->type != nullptr && _impl->castFunc != nullptr;
}

// --- Utility ---
void *PhBaseClassInfo::cast(void *derived) const {
  if (_impl && _impl->castFunc) {
    return _impl->castFunc(derived);
  }
  return nullptr;
}
