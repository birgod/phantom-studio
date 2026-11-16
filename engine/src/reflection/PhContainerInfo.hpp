#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhTypeTraits.hpp"
#include "reflection/PhVariant.hpp"

#include <concepts>
#include <functional>
#include <memory>
#include <typeinfo>
#include <vector>

class PhVariant;
class PhTypeInfo;

enum class PhContainerType : uint8_t { Sequential, Associative, Set };

// A reflected value object stored directly in a container (e.g. PhVector2f,
// PhSplineKnot2f). PhVariant only holds objects by pointer, so these elements
// are boxed into a shared_ptr on read and copied back out on write.
template <typename T>
concept PhContainerValueObject =
    std::is_class_v<T> && !std::is_same_v<T, std::string> &&
    !std::is_same_v<T, PhVariant> && !PhTypeTraits::AnyPointer<T> &&
    !PhTypeTraits::SharedPointer<T>;

template <typename T>
concept SequentialContainer = requires(T t) {
  { t.begin() } -> std::input_or_output_iterator;
  { t.end() } -> std::input_or_output_iterator;
  { t.size() } -> std::convertible_to<size_t>;
  typename T::value_type;
  requires !requires { typename T::key_type; };
  requires !std::is_same_v<T, std::string>;
  requires !std::is_same_v<T, std::wstring>;
  requires !std::is_same_v<T, std::u8string>;
  requires !std::is_same_v<T, std::u16string>;
  requires !std::is_same_v<T, std::u32string>;
};

template <typename T>
concept AssociativeContainer = requires(T t) {
  { t.begin() } -> std::input_or_output_iterator;
  { t.end() } -> std::input_or_output_iterator;
  { t.size() } -> std::convertible_to<size_t>;
  typename T::key_type;
  typename T::mapped_type;
  requires !std::is_same_v<T, std::string>;
};

template <typename T>
concept SetContainer = requires(T t) {
  { t.begin() } -> std::input_or_output_iterator;
  { t.end() } -> std::input_or_output_iterator;
  { t.size() } -> std::convertible_to<size_t>;
  typename T::key_type;
  requires !requires { typename T::mapped_type; };
};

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
  PhContainerType getType() const;
  const std::type_info &getContainerType() const;
  // Element / key / value types in both representations, as on
  // PhParameterInfo: the typeid identifies the C++ type, the PhTypeInfo is what
  // bindings and the property panel describe. Resolution is lazy.
  const std::type_info *getElementTypeId() const;
  const std::type_info *getKeyTypeId() const;
  const std::type_info *getValueTypeId() const;
  PhTypeInfo *getElementType() const;
  PhTypeInfo *getKeyType() const;
  PhTypeInfo *getValueType() const;
  // For elements (or mapped values) that are pointers -- T*, shared_ptr<T>,
  // PhRef<T> -- the type of what they point at; null otherwise. The element's
  // own typeid is the pointer, which reflection does not name, so without this
  // a list of nodes reads as a list of unknowns to bindings and to the API.
  PhTypeInfo *getElementObjectType() const;
  PhTypeInfo *getValueObjectType() const;

  // Setters for template implementation
  void setType(PhContainerType type);
  void setContainerType(const std::type_info *type);
  void setElementTypeId(const std::type_info *typeId);
  void setKeyTypeId(const std::type_info *typeId);
  void setValueTypeId(const std::type_info *typeId);
  void setElementObjectTypeId(const std::type_info *typeId);
  void setValueObjectTypeId(const std::type_info *typeId);

  // Operation setters
  void setGetSize(std::function<size_t(void *)> func);
  void setIsEmpty(std::function<bool(void *)> func);
  void setClear(std::function<void(void *)> func);
  void setGetAt(std::function<PhVariant(void *, size_t)> func);
  void setSetAt(std::function<void(void *, size_t, const PhVariant &)> func);
  void setPushBack(std::function<void(void *, const PhVariant &)> func);
  void setEraseAt(std::function<void(void *, size_t)> func);
  void setGetValue(std::function<PhVariant(void *, const PhVariant &)> func);
  void setSetValue(
      std::function<void(void *, const PhVariant &, const PhVariant &)> func);
  void setHasKey(std::function<bool(void *, const PhVariant &)> func);
  void setEraseKey(std::function<void(void *, const PhVariant &)> func);
  void setToVector(std::function<std::vector<PhVariant>(void *)> func);
  void setGetKeys(std::function<std::vector<PhVariant>(void *)> func);
  void setCreate(std::function<PhVariant()> func);

  // Operations
  size_t getSize(void *ptr) const;
  bool isEmpty(void *ptr) const;
  void clear(void *ptr) const;

  PhVariant getAt(void *ptr, size_t index) const;
  void setAt(void *ptr, size_t index, const PhVariant &value) const;
  void pushBack(void *ptr, const PhVariant &value) const;
  void eraseAt(void *ptr, size_t index) const;

  PhVariant getValue(void *ptr, const PhVariant &key) const;
  void setValue(void *ptr, const PhVariant &key, const PhVariant &value) const;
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

  info.setSetAt([](void *ptr, size_t index, const PhVariant &value) {
    auto &container = *static_cast<Container *>(ptr);
    if (index >= container.size())
      return;

    if constexpr (std::is_same_v<ValueType, PhVariant>) {
      if (auto it = container.begin(); index < container.size()) {
        std::ranges::advance(it, index);
        *it = value;
      }
    } else if constexpr (PhTypeTraits::SharedPointer<ValueType>) {
      using E = PhTypeTraits::pointer_element_type_t<ValueType>;
      auto element = value.getAs<E>();
      if (auto it = container.begin(); index < container.size()) {
        std::ranges::advance(it, index);
        *it = std::move(element);
      }
    } else if constexpr (PhContainerValueObject<ValueType>) {
      if (auto element = value.getAs<ValueType>())
        container[index] = *element;
    } else if constexpr (requires {
                           container[index] = value.getValue<ValueType>();
                         }) {
      container[index] = value.getValue<ValueType>();
    } else {
      auto it = container.begin();
      std::ranges::advance(it, index);
      *it = value.getValue<ValueType>();
    }
  });

  info.setPushBack([](void *ptr, const PhVariant &value) {
    auto &container = *static_cast<Container *>(ptr);
    if constexpr (std::is_same_v<ValueType, PhVariant>) {
      container.push_back(value);
    } else if constexpr (PhTypeTraits::SharedPointer<ValueType>) {
      using E = PhTypeTraits::pointer_element_type_t<ValueType>;
      container.push_back(value.getAs<E>());
    } else if constexpr (PhContainerValueObject<ValueType>) {
      if (auto element = value.getAs<ValueType>())
        container.push_back(*element);
    } else if constexpr (requires {
                           container.push_back(value.getValue<ValueType>());
                         }) {
      container.push_back(value.getValue<ValueType>());
    }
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

  info.setGetSize([](void *ptr) -> size_t {
    return static_cast<Container *>(ptr)->size();
  });

  info.setIsEmpty(
      [](void *ptr) -> bool { return static_cast<Container *>(ptr)->empty(); });

  info.setClear([](void *ptr) { static_cast<Container *>(ptr)->clear(); });

  info.setGetValue([](void *ptr, const PhVariant &key) -> PhVariant {
    auto &container = *static_cast<Container *>(ptr);
    auto it = container.find(key.getValue<KeyType>());
    if (it == container.end())
      return PhVariant();
    if constexpr (PhContainerValueObject<MappedType>)
      return PhVariant(std::make_shared<MappedType>(it->second));
    else
      return PhVariant(it->second);
  });

  info.setSetValue([](void *ptr, const PhVariant &key, const PhVariant &value) {
    auto &container = *static_cast<Container *>(ptr);
    // Mirror sequential push_back: a variant mapped type takes the value whole
    // (it is already what a variant holds -- asking it to convert to itself
    // throws), and shared_ptr values come back as object refs.
    if constexpr (std::is_same_v<MappedType, PhVariant>) {
      container[key.getValue<KeyType>()] = value;
    } else if constexpr (PhTypeTraits::SharedPointer<MappedType>) {
      using E = PhTypeTraits::pointer_element_type_t<MappedType>;
      container[key.getValue<KeyType>()] = value.getAs<E>();
    } else if constexpr (PhContainerValueObject<MappedType>) {
      if (auto element = value.getAs<MappedType>())
        container[key.getValue<KeyType>()] = *element;
    } else if constexpr (requires { value.getValue<MappedType>(); }) {
      container[key.getValue<KeyType>()] = value.getValue<MappedType>();
    }
  });

  info.setHasKey([](void *ptr, const PhVariant &key) -> bool {
    auto &container = *static_cast<Container *>(ptr);
    return container.contains(key.getValue<KeyType>());
  });

  info.setEraseKey([](void *ptr, const PhVariant &key) {
    auto &container = *static_cast<Container *>(ptr);
    container.erase(key.getValue<KeyType>());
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
