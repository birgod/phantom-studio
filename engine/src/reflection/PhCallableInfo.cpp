#include "reflection/PhCallableInfo.hpp"

#include "reflection/PhTypeChain.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"

#include <utility>

struct PhCallableInfo::Impl {
  std::string name;
  std::vector<PhParameterInfo> parameters;
  std::vector<const std::type_info *> parameterTypes;
  std::vector<PhVariant> defaultArguments;

  void rebuildParameterTypes() {
    parameterTypes.clear();
    parameterTypes.reserve(parameters.size());
    for (const auto &parameter : parameters)
      parameterTypes.push_back(parameter.getTypeId());
  }

  // Defaults bind to the trailing parameters, as they do in C++ itself.
  void applyDefaultArguments() {
    for (auto &parameter : parameters)
      parameter.clearDefaultValue();

    if (defaultArguments.empty() || defaultArguments.size() > parameters.size())
      return;

    const size_t start = parameters.size() - defaultArguments.size();
    for (size_t i = 0; i < defaultArguments.size(); ++i)
      parameters[start + i].setDefaultValue(defaultArguments[i]);
  }
};

PhCallableInfo::PhCallableInfo() : _impl(std::make_unique<Impl>()) {}
PhCallableInfo::~PhCallableInfo() = default;

PhCallableInfo::PhCallableInfo(const PhCallableInfo &other)
    : PhMetadataHolder(other), _impl(std::make_unique<Impl>(*other._impl)) {}

PhCallableInfo &PhCallableInfo::operator=(const PhCallableInfo &other) {
  if (this != &other) {
    PhMetadataHolder::operator=(other);
    _impl = std::make_unique<Impl>(*other._impl);
  }
  return *this;
}

PhCallableInfo::PhCallableInfo(PhCallableInfo &&) noexcept = default;
PhCallableInfo &PhCallableInfo::operator=(PhCallableInfo &&) noexcept = default;

const std::string &PhCallableInfo::getName() const { return _impl->name; }

void PhCallableInfo::setName(std::string name) {
  _impl->name = std::move(name);
}

size_t PhCallableInfo::getParameterCount() const {
  return _impl->parameters.size();
}

size_t PhCallableInfo::getRequiredParameterCount() const {
  return _impl->parameters.size() - _impl->defaultArguments.size();
}

const std::vector<PhParameterInfo> &PhCallableInfo::getParameters() const {
  return _impl->parameters;
}

void PhCallableInfo::setParameters(std::vector<PhParameterInfo> parameters) {
  _impl->parameters = std::move(parameters);
  _impl->rebuildParameterTypes();
  _impl->applyDefaultArguments();
}

void PhCallableInfo::setParameterNames(
    std::initializer_list<std::string_view> names) {
  auto parameters = _impl->parameters;
  size_t index = 0;
  for (std::string_view name : names) {
    if (index >= parameters.size())
      break;
    parameters[index++].setName(std::string(name));
  }
  setParameters(std::move(parameters));
}

const std::vector<const std::type_info *> &
PhCallableInfo::getParameterTypes() const {
  return _impl->parameterTypes;
}

void PhCallableInfo::setParameterTypes(
    const std::vector<const std::type_info *> &types) {
  _impl->parameterTypes = types;
  _impl->parameters.resize(types.size());
  for (size_t i = 0; i < types.size(); ++i)
    _impl->parameters[i].setTypeId(types[i]);
  _impl->applyDefaultArguments();
}

const std::vector<PhVariant> &PhCallableInfo::getDefaultArguments() const {
  return _impl->defaultArguments;
}

void PhCallableInfo::setDefaultArguments(const std::vector<PhVariant> &args) {
  _impl->defaultArguments = args;
  _impl->applyDefaultArguments();
}

bool PhCallableInfo::acceptsArgument(const PhVariant &value,
                                     const std::type_info &parameter) {
  if (value.canConvertTo(parameter) || upcastArgument(value, parameter))
    return true;
  // An enum arrives as the number behind it: PhVariant has no enum of its own,
  // and a caller that wrote a name had it resolved before the call.
  return value.isNumeric() && PhTypeRegistry::getEnumInfo(&parameter);
}

std::optional<PhVariant>
PhCallableInfo::upcastArgument(const PhVariant &value,
                               const std::type_info &parameter) {
  if ((!value.isRawRef() && !value.isObjectRef()) ||
      value.getTypeInfo() == parameter)
    return std::nullopt;
  PhTypeInfo *from = PhTypeRegistry::getType(&value.getTypeInfo());
  PhTypeInfo *to = PhTypeRegistry::getType(&parameter);
  if (!from || !to || from == to || !from->isDerivedFrom(to))
    return std::nullopt;
  if (value.isObjectRef()) {
    auto shared = value.getObjectRef();
    void *base = PhTypeChain::upcast(from, to, shared.get());
    if (!base)
      return std::nullopt;
    return PhVariant::fromSharedPtr(std::shared_ptr<void>(shared, base),
                                    &parameter);
  }
  void *base = PhTypeChain::upcast(from, to, value.getRawPtr());
  if (!base)
    return std::nullopt;
  return PhVariant::fromRawPtr(base, &parameter, false);
}

std::vector<PhVariant> PhCallableInfo::adaptArguments(
    std::span<const PhVariant> args,
    const std::vector<const std::type_info *> &parameters) {
  std::vector<PhVariant> adapted(args.begin(), args.end());
  for (size_t i = 0; i < adapted.size() && i < parameters.size(); ++i)
    if (parameters[i] && !adapted[i].canConvertTo(*parameters[i]))
      if (auto up = upcastArgument(adapted[i], *parameters[i]))
        adapted[i] = std::move(*up);
  return adapted;
}
