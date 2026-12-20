#pragma once

#include "reflection/PhCallableInfo.hpp"
#include "reflection/PhMetaKey.hpp"
#include "reflection/PhVariant.hpp"

#include <cstdint>
#include <initializer_list>
#include <string_view>
#include <type_traits>

// What a declaration leaves in hand: the builder, to go on declaring, and what
// was just declared, which the modifiers that follow it are about. So
// `.params(...)` / `.meta(...)` can only bind to what they follow.
template <typename Builder, typename Info> class PhDeclared : public Builder {
private:
  static constexpr bool IsCallable = std::is_base_of_v<PhCallableInfo, Info>;

  Info *_info;

public:
  PhDeclared(const Builder &builder, Info *info)
      : Builder(builder), _info(info) {}

  PhDeclared &meta(const PhMetaFlag &key) {
    _info->setMeta(key);
    return *this;
  }
  template <typename V>
  PhDeclared &meta(const PhMetaKey<V> &key,
                   typename PhMetaKey<V>::Argument value) {
    _info->setMeta(key, value);
    return *this;
  }
  // An enum is held as its number, as a property of one is.
  template <typename E>
    requires std::is_enum_v<E>
  PhDeclared &meta(const PhMetaKey<PhVariant> &key, E value) {
    return meta(key, PhVariant(static_cast<int64_t>(value)));
  }

  PhDeclared &params(std::initializer_list<std::string_view> names)
    requires IsCallable
  {
    _info->setParameterNames(names);
    return *this;
  }

  // Defaults bind to the trailing parameters, as they do in C++ itself.
  PhDeclared &defaults(std::initializer_list<PhVariant> values)
    requires IsCallable
  {
    _info->setDefaultArguments(values);
    return *this;
  }
};
