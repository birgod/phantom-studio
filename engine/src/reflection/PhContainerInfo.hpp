#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhTypeTraits.hpp"
#include "reflection/PhVariant.hpp"
#include "reflection/PhVariantCast.hpp"

#include <concepts>
#include <functional>
#include <memory>
#include <typeinfo>
#include <vector>

class PhVariant;
class PhTypeInfo;

enum class PhContainerType : uint8_t { Sequential, Associative, Set };

class PH_API PhContainerInfo {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhContainerInfo();
  ~PhContainerInfo();

  PhContainerInfo(const PhContainerInfo &other);
  PhContainerInfo &operator=(const PhContainerInfo &other);
  PhContainerInfo(PhContainerInfo &&) noexcept;
  PhContainerInfo &operator=(PhContainerInfo &&) noexcept;

  // Getters
  PhContainerType type() const;
  const std::type_info &containerType() const;
  // Element / key / value types in both representations, as on
  // PhParameterInfo: the typeid identifies the C++ type, the PhTypeInfo is what
  // bindings and the property panel describe. Resolution is lazy.
  const std::type_info *elementTypeId() const;
  const std::type_info *keyTypeId() const;
  const std::type_info *valueTypeId() const;
  PhTypeInfo *elementType() const;
  PhTypeInfo *keyType() const;
  PhTypeInfo *valueType() const;
  // For elements (or mapped values) that are pointers -- T*, shared_ptr<T>,
  // PhRef<T> -- the type of what they point at; null otherwise. The element's
  // own typeid is the pointer, which reflection does not name, so without this
  // a list of nodes reads as a list of unknowns to bindings and to the API.
  PhTypeInfo *elementObjectType() const;
  PhTypeInfo *valueObjectType() const;
  // What the elements (or mapped values) refer to when they are references to
  // PhObjects (shared ownership of one), which are saved by id.
  // Null otherwise: a list of T* lends its objects.
  PhTypeInfo *refType() const;

  // Setters for template implementation
  void setType(PhContainerType type);
  void setContainerType(const std::type_info *type);
  void setElementTypeId(const std::type_info *typeId);
  void setKeyTypeId(const std::type_info *typeId);
  void setValueTypeId(const std::type_info *typeId);
  void setElementObjectTypeId(const std::type_info *typeId);
  void setValueObjectTypeId(const std::type_info *typeId);
  void setHoldsReferences(bool holds);

  // Operation setters
  void setGetSize(std::function<size_t(void *)> func);
  void setIsEmpty(std::function<bool(void *)> func);
  void setClear(std::function<void(void *)> func);
  void setGetAt(std::function<PhVariant(void *, size_t)> func);
  void setSetAt(std::function<bool(void *, size_t, const PhVariant &)> func);
  void setPushBack(std::function<bool(void *, const PhVariant &)> func);
  void setEraseAt(std::function<void(void *, size_t)> func);
  void setGetValue(std::function<PhVariant(void *, const PhVariant &)> func);
  void setSetValue(
      std::function<bool(void *, const PhVariant &, const PhVariant &)> func);
  void setHasKey(std::function<bool(void *, const PhVariant &)> func);
  void setEraseKey(std::function<void(void *, const PhVariant &)> func);
  void setToVector(std::function<std::vector<PhVariant>(void *)> func);
  void setGetKeys(std::function<std::vector<PhVariant>(void *)> func);
  void setCreate(std::function<PhVariant()> func);

  // Operations
  size_t getSize(void *ptr) const;
  bool isEmpty(void *ptr) const;
  void clear(void *ptr) const;

  // Writing an element converts the value to what the container holds
  // (PhVariantCast). False when it is not that, and the container is as it was.
  PhVariant getAt(void *ptr, size_t index) const;
  bool setAt(void *ptr, size_t index, const PhVariant &value) const;
  bool pushBack(void *ptr, const PhVariant &value) const;
  void eraseAt(void *ptr, size_t index) const;

  PhVariant getValue(void *ptr, const PhVariant &key) const;
  bool setValue(void *ptr, const PhVariant &key, const PhVariant &value) const;
  bool hasKey(void *ptr, const PhVariant &key) const;
  void eraseKey(void *ptr, const PhVariant &key) const;

  std::vector<PhVariant> toVector(void *ptr) const;
  std::vector<PhVariant> getKeys(void *ptr) const;

  // An empty container of this type, held by the variant. A caller that has
  // elements but no container -- a list arriving as JSON, say -- needs one to
  // put them in, and only the registration knows what to build.
  PhVariant create() const;

  // Factory methods
  template <SequentialContainer Container>
  static PhContainerInfo createSequential();

  template <AssociativeContainer Container>
  static PhContainerInfo createAssociative();
};

// Template implementations
template <SequentialContainer Container>
PhContainerInfo PhContainerInfo::createSequential() {
  using ValueType = typename Container::value_type;

  PhContainerInfo info;
  info.setType(PhContainerType::Sequential);
  info.setContainerType(&typeid(Container));
  info.setElementTypeId(&typeid(ValueType));
  if constexpr (PhTypeTraits::AnyPointer<ValueType>)
    info.setElementObjectTypeId(
        &typeid(PhTypeTraits::pointer_element_type_t<ValueType>));
  info.setHoldsReferences(PhTypeTraits::ObjectReference<ValueType>);

  info.setGetSize([](void *ptr) -> size_t {
    return static_cast<Container *>(ptr)->size();
  });

  info.setIsEmpty(
      [](void *ptr) -> bool { return static_cast<Container *>(ptr)->empty(); });

  info.setClear([](void *ptr) { static_cast<Container *>(ptr)->clear(); });

  info.setGetAt([](void *ptr, size_t index) -> PhVariant {
    auto &container = *static_cast<Container *>(ptr);
    if (index >= container.size())
      return PhVariant();

    if constexpr (requires { container[index]; }) {
      if constexpr (std::is_same_v<ValueType, PhVariant>)
        return container[index];
      else if constexpr (PhContainerValueObject<ValueType>)
        return PhVariant(std::make_shared<ValueType>(container[index]));
      else
        return PhVariant(container[index]);
    } else {
      auto it = container.begin();
      std::ranges::advance(it, index);
      if constexpr (std::is_same_v<ValueType, PhVariant>)
        return *it;
      else if constexpr (PhContainerValueObject<ValueType>)
        return PhVariant(std::make_shared<ValueType>(*it));
      else
        return PhVariant(*it);
    }
  });

  info.setSetAt([](void *ptr, size_t index, const PhVariant &value) -> bool {
    auto &container = *static_cast<Container *>(ptr);
    if (index >= container.size())
      return false;
    const auto element = PhVariantCast::convert<ValueType>(value);
    if (!element)
      return false;
    auto it = container.begin();
    std::ranges::advance(it, index);
    *it = *element;
    return true;
  });

  info.setPushBack([](void *ptr, const PhVariant &value) -> bool {
    const auto element = PhVariantCast::convert<ValueType>(value);
    if (!element)
      return false;
    static_cast<Container *>(ptr)->push_back(*element);
    return true;
  });

  info.setEraseAt([](void *ptr, size_t index) {
    auto &container = *static_cast<Container *>(ptr);
    if (index >= container.size())
      return;

    auto it = container.begin();
    std::ranges::advance(it, index);
    container.erase(it);
  });

  info.setToVector([](void *ptr) -> std::vector<PhVariant> {
    auto &container = *static_cast<Container *>(ptr);
    std::vector<PhVariant> result;
    result.reserve(container.size());
    for (const auto &item : container) {
      if constexpr (std::is_same_v<ValueType, PhVariant>)
        result.push_back(item);
      else if constexpr (PhContainerValueObject<ValueType>)
        result.push_back(PhVariant(std::make_shared<ValueType>(item)));
      else
        result.push_back(PhVariant(item));
    }
    return result;
  });

  if constexpr (std::is_default_constructible_v<Container>) {
    info.setCreate(
        []() -> PhVariant { return PhVariant(std::make_shared<Container>()); });
  }

  return info;
}

template <AssociativeContainer Container>
PhContainerInfo PhContainerInfo::createAssociative() {
  using KeyType = typename Container::key_type;
  using MappedType = typename Container::mapped_type;

  PhContainerInfo info;
  info.setType(PhContainerType::Associative);
  info.setContainerType(&typeid(Container));
  info.setKeyTypeId(&typeid(KeyType));
  info.setValueTypeId(&typeid(MappedType));
  if constexpr (PhTypeTraits::AnyPointer<MappedType>)
    info.setValueObjectTypeId(
        &typeid(PhTypeTraits::pointer_element_type_t<MappedType>));
  info.setHoldsReferences(PhTypeTraits::ObjectReference<MappedType>);

  info.setGetSize([](void *ptr) -> size_t {
    return static_cast<Container *>(ptr)->size();
  });

  info.setIsEmpty(
      [](void *ptr) -> bool { return static_cast<Container *>(ptr)->empty(); });

  info.setClear([](void *ptr) { static_cast<Container *>(ptr)->clear(); });

  info.setGetValue([](void *ptr, const PhVariant &key) -> PhVariant {
    auto &container = *static_cast<Container *>(ptr);
    const auto wanted = PhVariantCast::convert<KeyType>(key);
    const auto it = wanted ? container.find(*wanted) : container.end();
    if (it == container.end())
      return PhVariant();
    if constexpr (PhContainerValueObject<MappedType>)
      return PhVariant(std::make_shared<MappedType>(it->second));
    else
      return PhVariant(it->second);
  });

  info.setSetValue(
      [](void *ptr, const PhVariant &key, const PhVariant &value) -> bool {
        const auto name = PhVariantCast::convert<KeyType>(key);
        const auto mapped = PhVariantCast::convert<MappedType>(value);
        if (!name || !mapped)
          return false;
        (*static_cast<Container *>(ptr))[*name] = *mapped;
        return true;
      });

  info.setHasKey([](void *ptr, const PhVariant &key) -> bool {
    const auto wanted = PhVariantCast::convert<KeyType>(key);
    return wanted && static_cast<Container *>(ptr)->contains(*wanted);
  });

  info.setEraseKey([](void *ptr, const PhVariant &key) {
    if (const auto wanted = PhVariantCast::convert<KeyType>(key))
      static_cast<Container *>(ptr)->erase(*wanted);
  });

  info.setGetKeys([](void *ptr) -> std::vector<PhVariant> {
    auto &container = *static_cast<Container *>(ptr);
    std::vector<PhVariant> result;
    result.reserve(container.size());
    for (const auto &[key, value] : container) {
      result.push_back(PhVariant(key));
    }
    return result;
  });

  info.setToVector([](void *ptr) -> std::vector<PhVariant> {
    auto &container = *static_cast<Container *>(ptr);
    std::vector<PhVariant> result;
    result.reserve(container.size() * 2);
    for (const auto &[key, value] : container) {
      result.push_back(PhVariant(key));
      result.push_back(PhVariant(value));
    }
    return result;
  });

  if constexpr (std::is_default_constructible_v<Container>) {
    info.setCreate(
        []() -> PhVariant { return PhVariant(std::make_shared<Container>()); });
  }

  return info;
}
