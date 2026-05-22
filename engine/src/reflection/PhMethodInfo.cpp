#include "PhMethodInfo.hpp"
#include "PhVariant.hpp"
#include <unordered_map>

struct PhMethodInfo::Impl {
  std::string name;
  const std::type_info *returnType = nullptr;
  bool isConst = false;
  bool isStatic = false;
  std::vector<const std::type_info *> parameterTypes;
  std::vector<PhVariant> defaultArguments;
  std::function<PhVariant(void *, PhVariant *, size_t)> invoke;
  std::unordered_map<std::string, PhVariant> metadata;
};

// --- Construction & Lifetime ---
PhMethodInfo::PhMethodInfo() : _impl(std::make_unique<Impl>()) {}
PhMethodInfo::~PhMethodInfo() = default;

// --- Copy & Move Semantics ---
PhMethodInfo::PhMethodInfo(const PhMethodInfo &other)
    : _impl(std::make_unique<Impl>(*other._impl)) {}

PhMethodInfo &PhMethodInfo::operator=(const PhMethodInfo &other) {
  if (this != &other) {
    _impl = std::make_unique<Impl>(*other._impl);
  }
  return *this;
}

PhMethodInfo::PhMethodInfo(PhMethodInfo &&) noexcept = default;
PhMethodInfo &PhMethodInfo::operator=(PhMethodInfo &&) noexcept = default;

// --- Public Interface ---
PhVariant PhMethodInfo::call(void *object,
                             std::span<const PhVariant> args) const {
  if (!_impl->invoke) {
    return PhVariant();
  }

  if (!isStatic() && object == nullptr) {
    return PhVariant();
  }

  const size_t parameterCount = _impl->parameterTypes.size();
  const auto &defaultArguments = _impl->defaultArguments;
  const size_t requiredParams = parameterCount - defaultArguments.size();

  if (args.size() < requiredParams || args.size() > parameterCount) {
    return PhVariant();
  }

  // Type checking
  for (size_t i = 0; i < args.size(); ++i) {
    if (_impl->parameterTypes[i] &&
        args[i].getTypeInfo() != *_impl->parameterTypes[i]) {
      return PhVariant();
    }
  }

  if (args.size() < parameterCount) {
    std::vector<PhVariant> finalArgs(args.begin(), args.end());
    size_t missingArgs = parameterCount - args.size();
    finalArgs.insert(finalArgs.end(), defaultArguments.end() - missingArgs,
                     defaultArguments.end());
    return _impl->invoke(object, finalArgs.data(), finalArgs.size());
  }

  return _impl->invoke(object, const_cast<PhVariant *>(args.data()),
                       args.size());
}

// --- Accessors ---
const std::string &PhMethodInfo::getName() const { return _impl->name; }
void PhMethodInfo::setName(const std::string &name) { _impl->name = name; }

const std::type_info *PhMethodInfo::getReturnType() const {
  return _impl->returnType;
}
void PhMethodInfo::setReturnType(const std::type_info *type) {
  _impl->returnType = type;
}

bool PhMethodInfo::isConst() const { return _impl->isConst; }
void PhMethodInfo::setConst(bool isConst) { _impl->isConst = isConst; }

bool PhMethodInfo::isStatic() const { return _impl->isStatic; }
void PhMethodInfo::setStatic(bool isStatic) { _impl->isStatic = isStatic; }

const std::vector<const std::type_info *> &
PhMethodInfo::getParameterTypes() const {
  return _impl->parameterTypes;
}
void PhMethodInfo::setParameterTypes(
    const std::vector<const std::type_info *> &types) {
  _impl->parameterTypes = types;
}

const std::vector<PhVariant> &PhMethodInfo::getDefaultArguments() const {
  return _impl->defaultArguments;
}
void PhMethodInfo::setDefaultArguments(const std::vector<PhVariant> &args) {
  _impl->defaultArguments = args;
}

void PhMethodInfo::setInvoke(
    std::function<PhVariant(void *, PhVariant *, size_t)> func) {
  _impl->invoke = std::move(func);
}

void PhMethodInfo::addMetadata(std::string_view key, const PhVariant &value) {
  _impl->metadata[std::string(key)] = value;
}

PhVariant PhMethodInfo::getMetadata(std::string_view key) const {
  auto it = _impl->metadata.find(std::string(key));
  return it != _impl->metadata.end() ? it->second : PhVariant();
}

bool PhMethodInfo::hasMetadata(std::string_view key) const {
  return _impl->metadata.contains(std::string(key));
}

std::vector<std::string> PhMethodInfo::getMetadataKeys() const {
  std::vector<std::string> keys;
  keys.reserve(_impl->metadata.size());
  for (const auto &[k, _] : _impl->metadata)
    keys.push_back(k);
  return keys;
}
