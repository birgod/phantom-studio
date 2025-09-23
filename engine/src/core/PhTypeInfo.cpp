#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

PhVariant PhTypeInfo::createImpl(std::span<const PhVariant> args) {
  if (isSingleton()) {
    if (!args.empty()) {
      return PhVariant();
    }
    return getInstance();
  }

  if (_isAbstract) {
    return PhVariant();
  }

  std::vector<PhTypeInfo *> argTypes;
  argTypes.reserve(args.size());

  for (const auto &arg : args) {
    std::type_index index = arg.getTypeIndex();
    argTypes.push_back(PhTypeRegistry::getType(index));
  }

  auto *ctor = getConstructor(argTypes);
  if (!ctor) {
    return PhVariant();
  }

  std::vector<PhVariant> finalArgs(args.begin(), args.end());
  if (args.size() < ctor->parameterCount) {
    size_t missingArgs = ctor->parameterCount - args.size();
    finalArgs.insert(finalArgs.end(),
                     ctor->defaultArguments.end() - missingArgs,
                     ctor->defaultArguments.end());
  }

  return ctor->construct(finalArgs.data(), finalArgs.size());
}
