#pragma once

#include "PhBaseClassInfo.hpp"
#include "PhConstructorInfo.hpp"
#include "PhContainerInfo.hpp"
#include "PhEnumInfo.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhTypeTraits.hpp"
#include "PhVariant.hpp"
#include <format>
#include <list>
#include <string_view>
#include <type_traits>
#include <utility>

// PhInstance<T> proxy class for convenient instance handling.
template <typename T> class PhInstance {
private:
  PhVariant _variant;
  std::shared_ptr<T> _ptr;

public:
  explicit PhInstance(PhVariant variant)
      : _variant(std::move(variant)), _ptr(_variant.getAs<T>()) {}

  std::shared_ptr<T> operator->() const { return _ptr; }
  T &operator*() const { return *_ptr; }
  explicit operator bool() const { return _ptr != nullptr; }
  T *get() const { return _ptr.get(); }
  const PhVariant &getVariant() const { return _variant; }
};

template <typename T> class PhType {
private:
  PhTypeInfo *_typeInfo;

  // Helper: Generate container type name (human-readable)
  template <typename Container> static std::string getContainerTypeName() {
    if constexpr (requires { typename Container::value_type; }) {
      using ValueType = typename Container::value_type;
      if constexpr (std::is_same_v<Container, std::vector<ValueType>>) {
        return std::format("vector<{}>", PhTypeTraits::typeNameOf<ValueType>());
      }
      if constexpr (std::is_same_v<Container, std::list<ValueType>>) {
        return std::format("list<{}>", PhTypeTraits::typeNameOf<ValueType>());
      }
    }
    return PhTypeTraits::typeNameOf<Container>();
  }

  // Helper: Register container type if needed
  template <typename Container> static PhTypeInfo *ensureContainerRegistered() {
    auto *containerType = PhTypeRegistry::getType<Container>();
    if (!containerType) {
      containerType = PhTypeRegistry::registerType<Container>(
          getContainerTypeName<Container>());

      if constexpr (SequentialContainer<Container>) {
        containerType->setContainerInfo(
            PhContainerInfo::createSequential<Container>());
      } else if constexpr (AssociativeContainer<Container>) {
        containerType->setContainerInfo(
            PhContainerInfo::createAssociative<Container>());
      }
    }
    return containerType;
  }

  template <typename TargetType>
  static decltype(auto) getArgumentFromVariant(const PhVariant &v) {
    using DecayedType = std::decay_t<TargetType>;

    if constexpr (PhTypeTraits::SmartPointer<DecayedType>) {
      using ContainedType = typename DecayedType::element_type;
      return v.template getAs<ContainedType>();
    } else if constexpr (std::is_pointer_v<DecayedType>) {
      return v.template getValue<TargetType>();
    } else if constexpr (SequentialContainer<DecayedType> ||
                         AssociativeContainer<DecayedType>) {
      auto ptr = v.getAs<DecayedType>();
      if (!ptr) {
        static DecayedType empty;
        return (const DecayedType &)empty;
      }
      return (const DecayedType &)*ptr;
    } else if constexpr (!PhVariantBasicType<DecayedType> &&
                         std::is_class_v<DecayedType>) {
      auto ptr = v.getAs<DecayedType>();
      if (!ptr) {
        throw std::runtime_error(
            std::format("Failed to get object of type '{}' from PhVariant.",
                        PhTypeTraits::typeNameOf<DecayedType>()));
      }
      return *ptr;
    } else {
      return v.template getValue<DecayedType>();
    }
  }

  template <typename ResultType>
  static PhVariant resultToVariant(ResultType &&result) {
    using DecayedType = std::decay_t<ResultType>;

    if constexpr (std::is_void_v<DecayedType>) {
      return PhVariant();
    } else if constexpr (SequentialContainer<DecayedType> ||
                         AssociativeContainer<DecayedType>) {
      return PhVariant(
          std::make_shared<DecayedType>(std::forward<ResultType>(result)));
    } else if constexpr (PhVariantBasicType<DecayedType>) {
      return PhVariant(std::forward<ResultType>(result));
    } else {
      return PhVariant(
          std::make_shared<DecayedType>(std::forward<ResultType>(result)));
    }
  }

  template <typename... Args, size_t... Is>
  static PhVariant constructHelper(PhVariant *args,
                                   std::index_sequence<Is...>) {
    return PhVariant(
        std::make_shared<T>(getArgumentFromVariant<Args>(args[Is])...));
  }

  template <typename RetType, typename... Args, size_t... Is>
  static PhVariant invokeHelper(void *obj, auto method, PhVariant *args,
                                std::index_sequence<Is...>) {
    T *instance = static_cast<T *>(obj);
    if constexpr (std::is_void_v<RetType>) {
      (instance->*method)(getArgumentFromVariant<Args>(args[Is])...);
      return PhVariant();
    } else {
      return resultToVariant(
          (instance->*method)(getArgumentFromVariant<Args>(args[Is])...));
    }
  }

  template <typename RetType, typename... Args, size_t... Is>
  static PhVariant invokeConstHelper(void *obj, auto method, PhVariant *args,
                                     std::index_sequence<Is...>) {
    const T *instance = static_cast<const T *>(obj);
    if constexpr (std::is_void_v<RetType>) {
      (instance->*method)(getArgumentFromVariant<Args>(args[Is])...);
      return PhVariant();
    } else {
      return resultToVariant(
          (instance->*method)(getArgumentFromVariant<Args>(args[Is])...));
    }
  }

  template <typename E> class EnumBuilder {
    PhType &_parent;
    PhEnumInfo *_enumInfo;

  public:
    EnumBuilder(PhType &parent, std::string_view name) : _parent(parent) {
      using UnderlyingType = std::underlying_type_t<E>;
      _enumInfo = PhTypeRegistry::registerEnum<E>(name);
      auto *enumTypeInfo = PhTypeRegistry::getType<E>();
      if (!enumTypeInfo)
        enumTypeInfo = PhTypeRegistry::registerType<E>(name);
      enumTypeInfo->setEnumInfo(_enumInfo);
      parent._typeInfo->addInnerEnum(name, _enumInfo);
    }

    EnumBuilder &value(std::string_view name, E val) {
      _enumInfo->addValue(name, static_cast<int64_t>(val));
      return *this;
    }

    EnumBuilder &flags() {
      _enumInfo->setIsFlags(true);
      return *this;
    }

    PhType &end_enum() { return _parent; }
  };

public:
  explicit PhType(std::string_view name) {
    _typeInfo = PhTypeRegistry::registerType<T>(name);
    _typeInfo->setSize(sizeof(T));
    _typeInfo->setAlignment(alignof(T));

    if constexpr (std::is_copy_constructible_v<T>) {
      _typeInfo->setCopyConstructible(true);
    }
    if constexpr (std::is_move_constructible_v<T>) {
      _typeInfo->setMoveConstructible(true);
    }
    if constexpr (std::is_abstract_v<T>) {
      _typeInfo->setAbstract(true);
    }
  }

  template <typename... Args> PhType &constructor() {
    PhConstructorInfo ctorInfo;

    if constexpr (sizeof...(Args) > 0) {
      ctorInfo.setParameterTypes(
          {&typeid(PhTypeTraits::get_reflected_type_t<std::decay_t<Args>>)...});
    }

    ctorInfo.setConstruct([](PhVariant *args, size_t) -> PhVariant {
      if constexpr (sizeof...(Args) == 0) {
        return PhVariant(std::make_shared<T>());
      } else {
        return constructHelper<Args...>(args,
                                        std::index_sequence_for<Args...>{});
      }
    });

    _typeInfo->addConstructor(std::move(ctorInfo));
    return *this;
  }

  template <typename E>
    requires std::is_enum_v<E>
  EnumBuilder<E> begin_enum(std::string_view name) {
    return EnumBuilder<E>(*this, name);
  }

  template <typename GetterType, typename SetterType>
  PhType &property(std::string_view name, GetterType (T::*getter)() const,
                   void (T::*setter)(SetterType)) {
    PhPropertyInfo propInfo;
    propInfo.setName(std::string(name));

    using DecayedPropType = std::decay_t<GetterType>;
    using DecayedSetterType = std::decay_t<SetterType>;
    static_assert(std::is_same_v<DecayedPropType, DecayedSetterType>,
                  "Getter return type and setter parameter type must match "
                  "after removing cv/ref qualifiers.");

    // Pointer type handling
    if constexpr (PhTypeTraits::AnyPointer<DecayedPropType>) {
      using ElementType = PhTypeTraits::pointer_element_type_t<DecayedPropType>;

      auto *elementTypeInfo = PhTypeRegistry::getType<ElementType>();
      if (!elementTypeInfo) {
        elementTypeInfo = PhTypeRegistry::registerType<ElementType>(
            PhTypeTraits::typeNameOf<ElementType>());
      }
      propInfo.setType(elementTypeInfo);

      // Getter
      if constexpr (PhTypeTraits::PhSharedRefPointer<DecayedPropType>) {
        propInfo.addMetadata("refType",
                             PhVariant(PhTypeTraits::typeNameOf<ElementType>()));
        propInfo.setGetter([getter](void *obj) -> PhVariant {
          auto ref = (static_cast<const T *>(obj)->*getter)();
          return PhVariant(ref.shared());
        });
      } else if constexpr (PhTypeTraits::PhRefPointer<DecayedPropType>) {
        propInfo.addMetadata("refType",
                             PhVariant(PhTypeTraits::typeNameOf<ElementType>()));
        propInfo.setGetter([getter](void *obj) -> PhVariant {
          auto ref = (static_cast<const T *>(obj)->*getter)();
          return PhVariant(ref.get());
        });
      } else if constexpr (PhTypeTraits::PhWeakRefPointer<DecayedPropType>) {
        propInfo.addMetadata("refType",
                             PhVariant(PhTypeTraits::typeNameOf<ElementType>()));
        propInfo.setGetter([getter](void *obj) -> PhVariant {
          auto ref = (static_cast<const T *>(obj)->*getter)();
          return PhVariant(ref.get());
        });
      } else if constexpr (PhTypeTraits::SharedPointer<DecayedPropType>) {
        propInfo.setGetter([getter](void *obj) -> PhVariant {
          auto ptr = (static_cast<const T *>(obj)->*getter)();
          return PhVariant(ptr);
        });
      } else if constexpr (PhTypeTraits::WeakPointer<DecayedPropType>) {
        propInfo.setGetter([getter](void *obj) -> PhVariant {
          auto weak = (static_cast<const T *>(obj)->*getter)();
          return PhVariant(weak);
        });
      } else if constexpr (PhTypeTraits::RawPointer<DecayedPropType>) {
        propInfo.setGetter([getter](void *obj) -> PhVariant {
          auto *rawPtr = (static_cast<const T *>(obj)->*getter)();
          return PhVariant(rawPtr);
        });
      }

      // Setter
      if (setter) {
        if constexpr (PhTypeTraits::PhSharedRefPointer<DecayedPropType>) {
          propInfo.setSetter([setter](void *obj, const PhVariant &value) {
            auto ptr = value.getAs<ElementType>();
            DecayedPropType ref(ptr);
            (static_cast<T *>(obj)->*setter)(ref);
          });
        } else if constexpr (PhTypeTraits::PhRefPointer<DecayedPropType> ||
                             PhTypeTraits::PhWeakRefPointer<DecayedPropType>) {
          propInfo.setSetter([setter](void *obj, const PhVariant &value) {
            auto *rawPtr = value.getValue<ElementType *>();
            DecayedPropType ref(rawPtr);
            (static_cast<T *>(obj)->*setter)(ref);
          });
        } else if constexpr (PhTypeTraits::SharedPointer<DecayedPropType>) {
          propInfo.setSetter([setter](void *obj, const PhVariant &value) {
            auto ptr = value.getAs<ElementType>();
            (static_cast<T *>(obj)->*setter)(ptr);
          });
        } else if constexpr (PhTypeTraits::WeakPointer<DecayedPropType>) {
          propInfo.setSetter([setter](void *obj, const PhVariant &value) {
            auto weak = value.getWeakAs<ElementType>();
            (static_cast<T *>(obj)->*setter)(weak);
          });
        } else if constexpr (PhTypeTraits::RawPointer<DecayedPropType>) {
          propInfo.setSetter([setter](void *obj, const PhVariant &value) {
            auto *rawPtr = value.getValue<DecayedPropType>();
            (static_cast<T *>(obj)->*setter)(rawPtr);
          });
        }
      }
    }
    // Container handling
    else if constexpr (SequentialContainer<DecayedPropType> ||
                       AssociativeContainer<DecayedPropType>) {
      auto *containerType = ensureContainerRegistered<DecayedPropType>();
      propInfo.setType(containerType);

      propInfo.setGetter([getter](void *obj) -> PhVariant {
        auto &container = (static_cast<const T *>(obj)->*getter)();
        return PhVariant(std::make_shared<DecayedPropType>(container));
      });

      if (setter) {
        propInfo.setSetter([setter](void *obj, const PhVariant &value) {
          auto ptr = value.getAs<DecayedPropType>();
          if (ptr) {
            (static_cast<T *>(obj)->*setter)(*ptr);
          }
        });
      }
    }
    // Normal property handling
    else {
      propInfo.setType(PhTypeRegistry::getType<DecayedPropType>());

      propInfo.setGetter([getter](void *obj) -> PhVariant {
        if constexpr (std::is_enum_v<DecayedPropType>) {
          auto value = (static_cast<const T *>(obj)->*getter)();
          return PhVariant(
              static_cast<std::underlying_type_t<DecayedPropType>>(value));
        } else if constexpr (std::is_class_v<DecayedPropType> &&
                             !std::is_same_v<DecayedPropType, std::string>) {
          return PhVariant(std::make_shared<DecayedPropType>(
              (static_cast<const T *>(obj)->*getter)()));
        } else {
          return PhVariant((static_cast<const T *>(obj)->*getter)());
        }
      });

      if (setter) {
        propInfo.setSetter([setter](void *obj, const PhVariant &value) {
          using ValueType = DecayedPropType;
          if constexpr (std::is_enum_v<ValueType>) {
            auto enumValue = static_cast<ValueType>(value.toInt64());
            (static_cast<T *>(obj)->*setter)(enumValue);
          } else if constexpr (std::is_class_v<ValueType> &&
                               !std::is_same_v<ValueType, std::string>) {
            if (auto ptr = value.getAs<ValueType>()) {
              (static_cast<T *>(obj)->*setter)(*ptr);
            } else if (const auto *rawPtr =
                           static_cast<const ValueType *>(value.getRawPtr())) {
              (static_cast<T *>(obj)->*setter)(*rawPtr);
            }
          } else {
            (static_cast<T *>(obj)->*setter)(value.getValue<ValueType>());
          }
        });
      }
    }

    _typeInfo->addProperty(std::move(propInfo));
    return *this;
  }

  template <typename PropType>
  PhType &property(std::string_view name, PropType T::*memberPtr) {
    PhPropertyInfo propInfo;
    propInfo.setName(std::string(name));

    using DecayedPropType = std::decay_t<PropType>;

    // Pointer type handling
    if constexpr (PhTypeTraits::AnyPointer<DecayedPropType>) {
      using ElementType = PhTypeTraits::pointer_element_type_t<DecayedPropType>;

      auto *elementTypeInfo = PhTypeRegistry::getType<ElementType>();
      if (!elementTypeInfo) {
        elementTypeInfo = PhTypeRegistry::registerType<ElementType>(
            PhTypeTraits::typeNameOf<ElementType>());
      }
      propInfo.setType(elementTypeInfo);

      if constexpr (PhTypeTraits::PhSharedRefPointer<DecayedPropType>) {
        propInfo.addMetadata("refType",
                             PhVariant(PhTypeTraits::typeNameOf<ElementType>()));
        propInfo.setGetter([memberPtr](void *obj) -> PhVariant {
          return PhVariant((static_cast<T *>(obj)->*memberPtr).shared());
        });
        propInfo.setSetter([memberPtr](void *obj, const PhVariant &value) {
          auto ptr = value.getAs<ElementType>();
          static_cast<T *>(obj)->*memberPtr = DecayedPropType(ptr);
        });
      } else if constexpr (PhTypeTraits::PhRefPointer<DecayedPropType> ||
                           PhTypeTraits::PhWeakRefPointer<DecayedPropType>) {
        propInfo.addMetadata("refType",
                             PhVariant(PhTypeTraits::typeNameOf<ElementType>()));
        propInfo.setGetter([memberPtr](void *obj) -> PhVariant {
          return PhVariant((static_cast<T *>(obj)->*memberPtr).get());
        });
        propInfo.setSetter([memberPtr](void *obj, const PhVariant &value) {
          auto *rawPtr = value.getValue<ElementType *>();
          static_cast<T *>(obj)->*memberPtr = DecayedPropType(rawPtr);
        });
      } else if constexpr (PhTypeTraits::SharedPointer<DecayedPropType>) {
        propInfo.setGetter([memberPtr](void *obj) -> PhVariant {
          return PhVariant(static_cast<T *>(obj)->*memberPtr);
        });
        propInfo.setSetter([memberPtr](void *obj, const PhVariant &value) {
          auto ptr = value.getAs<ElementType>();
          static_cast<T *>(obj)->*memberPtr = ptr;
        });
      } else if constexpr (PhTypeTraits::WeakPointer<DecayedPropType>) {
        propInfo.setGetter([memberPtr](void *obj) -> PhVariant {
          return PhVariant(static_cast<T *>(obj)->*memberPtr);
        });
        propInfo.setSetter([memberPtr](void *obj, const PhVariant &value) {
          auto weak = value.getWeakAs<ElementType>();
          static_cast<T *>(obj)->*memberPtr = weak;
        });
      } else if constexpr (PhTypeTraits::RawPointer<DecayedPropType>) {
        propInfo.setGetter([memberPtr](void *obj) -> PhVariant {
          return PhVariant(static_cast<T *>(obj)->*memberPtr);
        });
        propInfo.setSetter([memberPtr](void *obj, const PhVariant &value) {
          static_cast<T *>(obj)->*memberPtr = value.getValue<DecayedPropType>();
        });
      }
    }
    // Container handling
    else if constexpr (SequentialContainer<DecayedPropType> ||
                       AssociativeContainer<DecayedPropType>) {
      auto *containerType = ensureContainerRegistered<DecayedPropType>();
      propInfo.setType(containerType);

      propInfo.setGetter([memberPtr](void *obj) -> PhVariant {
        auto &container = static_cast<T *>(obj)->*memberPtr;
        return PhVariant(std::make_shared<DecayedPropType>(container));
      });

      propInfo.setSetter([memberPtr](void *obj, const PhVariant &value) {
        auto ptr = value.getAs<DecayedPropType>();
        if (ptr) {
          static_cast<T *>(obj)->*memberPtr = *ptr;
        }
      });
    }
    // Normal property handling
    else {
      // For enum member types: ensure a PhTypeInfo placeholder exists so that
      // prop->getType()->isEnum() works even if PhEnum<E> runs after this.
      if constexpr (std::is_enum_v<DecayedPropType>) {
        auto *enumTypeInfo = PhTypeRegistry::getType<DecayedPropType>();
        if (!enumTypeInfo)
          enumTypeInfo = PhTypeRegistry::registerType<DecayedPropType>(
              PhTypeTraits::typeNameOf<DecayedPropType>());
        propInfo.setType(enumTypeInfo);
      } else {
        propInfo.setType(PhTypeRegistry::getType<DecayedPropType>());
      }

      propInfo.setGetter([memberPtr](void *obj) -> PhVariant {
        if constexpr (std::is_enum_v<PropType>) {
          auto value = static_cast<T *>(obj)->*memberPtr;
          return PhVariant(
              static_cast<std::underlying_type_t<PropType>>(value));
        } else if constexpr (std::is_class_v<DecayedPropType> &&
                             !std::is_same_v<DecayedPropType, std::string>) {
          // Nested struct: return as raw reference so callers can
          // inspect/mutate via the reflection system
          return PhVariant::fromReference(static_cast<T *>(obj)->*memberPtr);
        } else {
          return PhVariant(static_cast<T *>(obj)->*memberPtr);
        }
      });

      propInfo.setSetter([memberPtr](void *obj, const PhVariant &value) {
        using ValueType = std::decay_t<PropType>;
        if constexpr (std::is_enum_v<ValueType>) {
          static_cast<T *>(obj)->*memberPtr =
              static_cast<ValueType>(value.toInt64());
        } else if constexpr (std::is_class_v<ValueType> &&
                             !std::is_same_v<ValueType, std::string>) {
          // Copy-assign from raw pointer or shared pointer
          if (const auto *rawPtr =
                  static_cast<const ValueType *>(value.getRawPtr())) {
            static_cast<T *>(obj)->*memberPtr = *rawPtr;
          } else if (auto sharedPtr = value.getAs<ValueType>()) {
            static_cast<T *>(obj)->*memberPtr = *sharedPtr;
          }
        } else {
          static_cast<T *>(obj)->*memberPtr = value.getValue<ValueType>();
        }
      });
    }

    _typeInfo->addProperty(std::move(propInfo));
    return *this;
  }

  template <typename PropType>
  PhType &readonly_property(std::string_view name,
                            PropType (T::*getter)() const) {
    PhPropertyInfo propInfo;
    propInfo.setName(std::string(name));

    using DecayedPropType = std::decay_t<PropType>;

    // Pointer type handling
    if constexpr (PhTypeTraits::AnyPointer<DecayedPropType>) {
      using ElementType = PhTypeTraits::pointer_element_type_t<DecayedPropType>;

      auto *elementTypeInfo = PhTypeRegistry::getType<ElementType>();
      if (!elementTypeInfo) {
        elementTypeInfo = PhTypeRegistry::registerType<ElementType>(
            PhTypeTraits::typeNameOf<ElementType>());
      }
      propInfo.setType(elementTypeInfo);

      if constexpr (PhTypeTraits::PhSharedRefPointer<DecayedPropType>) {
        propInfo.addMetadata("refType",
                             PhVariant(PhTypeTraits::typeNameOf<ElementType>()));
        propInfo.setGetter([getter](void *obj) -> PhVariant {
          auto ref = (static_cast<const T *>(obj)->*getter)();
          return PhVariant(ref.shared());
        });
      } else if constexpr (PhTypeTraits::PhRefPointer<DecayedPropType> ||
                           PhTypeTraits::PhWeakRefPointer<DecayedPropType>) {
        propInfo.addMetadata("refType",
                             PhVariant(PhTypeTraits::typeNameOf<ElementType>()));
        propInfo.setGetter([getter](void *obj) -> PhVariant {
          auto ref = (static_cast<const T *>(obj)->*getter)();
          return PhVariant(ref.get());
        });
      } else if constexpr (PhTypeTraits::SharedPointer<DecayedPropType>) {
        propInfo.setGetter([getter](void *obj) -> PhVariant {
          auto ptr = (static_cast<const T *>(obj)->*getter)();
          return PhVariant(ptr);
        });
      } else if constexpr (PhTypeTraits::WeakPointer<DecayedPropType>) {
        propInfo.setGetter([getter](void *obj) -> PhVariant {
          auto weak = (static_cast<const T *>(obj)->*getter)();
          return PhVariant(weak);
        });
      } else if constexpr (PhTypeTraits::RawPointer<DecayedPropType>) {
        propInfo.setGetter([getter](void *obj) -> PhVariant {
          auto *rawPtr = (static_cast<const T *>(obj)->*getter)();
          return PhVariant(rawPtr);
        });
      }
    }
    // Container handling
    else if constexpr (SequentialContainer<DecayedPropType> ||
                       AssociativeContainer<DecayedPropType>) {
      auto *containerType = ensureContainerRegistered<DecayedPropType>();
      propInfo.setType(containerType);

      propInfo.setGetter([getter](void *obj) -> PhVariant {
        auto &container = (static_cast<const T *>(obj)->*getter)();
        return PhVariant(std::make_shared<DecayedPropType>(container));
      });
    }
    // Normal property handling
    else {
      propInfo.setType(PhTypeRegistry::getType<DecayedPropType>());

      propInfo.setGetter([getter](void *obj) -> PhVariant {
        if constexpr (std::is_enum_v<PropType>) {
          auto value = (static_cast<const T *>(obj)->*getter)();
          return PhVariant(
              static_cast<std::underlying_type_t<PropType>>(value));
        } else if constexpr (std::is_class_v<DecayedPropType> &&
                             !std::is_same_v<DecayedPropType, std::string>) {
          return PhVariant(std::make_shared<DecayedPropType>(
              (static_cast<const T *>(obj)->*getter)()));
        } else {
          return PhVariant((static_cast<const T *>(obj)->*getter)());
        }
      });
    }

    _typeInfo->addProperty(std::move(propInfo));
    return *this;
  }

  // Lambda/callable-based property (getter + setter)
  template <typename GetFn, typename SetFn>
    requires(!std::is_member_function_pointer_v<std::decay_t<GetFn>> &&
             !std::is_member_pointer_v<std::decay_t<GetFn>>)
  PhType &property(std::string_view name, GetFn &&getter_fn,
                   SetFn &&setter_fn) {
    using PropType = std::decay_t<std::invoke_result_t<GetFn, const T &>>;

    PhPropertyInfo propInfo;
    propInfo.setName(std::string(name));
    propInfo.setType(PhTypeRegistry::getType<PropType>());

    propInfo.setGetter(
        [gfn = std::forward<GetFn>(getter_fn)](void *obj) -> PhVariant {
          const T *instance = static_cast<const T *>(obj);
          if constexpr (std::is_class_v<PropType> &&
                        !std::is_same_v<PropType, std::string>) {
            return PhVariant(std::make_shared<PropType>(gfn(*instance)));
          } else {
            return PhVariant(gfn(*instance));
          }
        });

    propInfo.setSetter([sfn = std::forward<SetFn>(setter_fn)](
                           void *obj, const PhVariant &value) {
      T *instance = static_cast<T *>(obj);
      if constexpr (std::is_class_v<PropType> &&
                    !std::is_same_v<PropType, std::string>) {
        if (auto ptr = value.getAs<PropType>()) {
          sfn(*instance, *ptr);
        } else if (const auto *rawPtr =
                       static_cast<const PropType *>(value.getRawPtr())) {
          sfn(*instance, *rawPtr);
        }
      } else {
        sfn(*instance, value.getValue<PropType>());
      }
    });

    _typeInfo->addProperty(std::move(propInfo));
    return *this;
  }

  // Lambda/callable-based readonly property
  template <typename GetFn>
    requires(!std::is_member_function_pointer_v<std::decay_t<GetFn>> &&
             !std::is_member_pointer_v<std::decay_t<GetFn>>)
  PhType &readonly_property(std::string_view name, GetFn &&getter_fn) {
    using PropType = std::decay_t<std::invoke_result_t<GetFn, const T &>>;

    PhPropertyInfo propInfo;
    propInfo.setName(std::string(name));
    propInfo.setType(PhTypeRegistry::getType<PropType>());

    propInfo.setGetter(
        [gfn = std::forward<GetFn>(getter_fn)](void *obj) -> PhVariant {
          const T *instance = static_cast<const T *>(obj);
          if constexpr (std::is_class_v<PropType> &&
                        !std::is_same_v<PropType, std::string>) {
            return PhVariant(std::make_shared<PropType>(gfn(*instance)));
          } else {
            return PhVariant(gfn(*instance));
          }
        });

    _typeInfo->addProperty(std::move(propInfo));
    return *this;
  }

  template <typename RetType, typename... Args>
  PhType &method(std::string_view name, RetType (T::*methodPtr)(Args...)) {
    PhMethodInfo methodInfo;
    methodInfo.setName(std::string(name));

    using DecayedRetType = std::decay_t<RetType>;
    if constexpr (SequentialContainer<DecayedRetType> ||
                  AssociativeContainer<DecayedRetType>) {
      ensureContainerRegistered<DecayedRetType>();
    }
    methodInfo.setReturnType(
        &typeid(PhTypeTraits::get_reflected_type_t<RetType>));

    methodInfo.setConst(false);
    methodInfo.setStatic(false);

    if constexpr (sizeof...(Args) > 0) {
      (
          []() {
            using DecayedArg = std::decay_t<Args>;
            if constexpr (SequentialContainer<DecayedArg> ||
                          AssociativeContainer<DecayedArg>) {
              ensureContainerRegistered<DecayedArg>();
            }
          }(),
          ...);

      methodInfo.setParameterTypes(
          {&typeid(PhTypeTraits::get_reflected_type_t<std::decay_t<Args>>)...});
    }

    methodInfo.setInvoke([methodPtr](void *obj, PhVariant *args,
                                     size_t) -> PhVariant {
      return invokeHelper<RetType, Args...>(obj, methodPtr, args,
                                            std::index_sequence_for<Args...>{});
    });

    _typeInfo->addMethod(std::move(methodInfo));
    return *this;
  }

  template <typename RetType, typename... Args>
  PhType &method(std::string_view name,
                 RetType (T::*methodPtr)(Args...) const) {
    PhMethodInfo methodInfo;
    methodInfo.setName(std::string(name));

    using DecayedRetType = std::decay_t<RetType>;
    if constexpr (SequentialContainer<DecayedRetType> ||
                  AssociativeContainer<DecayedRetType>) {
      ensureContainerRegistered<DecayedRetType>();
    }
    methodInfo.setReturnType(
        &typeid(PhTypeTraits::get_reflected_type_t<RetType>));

    methodInfo.setConst(true);
    methodInfo.setStatic(false);

    if constexpr (sizeof...(Args) > 0) {
      (
          []() {
            using DecayedArg = std::decay_t<Args>;
            if constexpr (SequentialContainer<DecayedArg> ||
                          AssociativeContainer<DecayedArg>) {
              ensureContainerRegistered<DecayedArg>();
            }
          }(),
          ...);

      methodInfo.setParameterTypes(
          {&typeid(PhTypeTraits::get_reflected_type_t<std::decay_t<Args>>)...});
    }

    methodInfo.setInvoke(
        [methodPtr](void *obj, PhVariant *args, size_t) -> PhVariant {
          return invokeConstHelper<RetType, Args...>(
              obj, methodPtr, args, std::index_sequence_for<Args...>{});
        });

    _typeInfo->addMethod(std::move(methodInfo));
    return *this;
  }

  template <typename RetType, typename... Args>
  PhType &static_method(std::string_view name, RetType (*funcPtr)(Args...)) {
    PhMethodInfo methodInfo;
    methodInfo.setName(std::string(name));

    using DecayedRetType = std::decay_t<RetType>;
    if constexpr (SequentialContainer<DecayedRetType> ||
                  AssociativeContainer<DecayedRetType>) {
      ensureContainerRegistered<DecayedRetType>();
    }
    methodInfo.setReturnType(
        &typeid(PhTypeTraits::get_reflected_type_t<RetType>));

    methodInfo.setConst(false);
    methodInfo.setStatic(true);

    if constexpr (sizeof...(Args) > 0) {
      (
          []() {
            using DecayedArg = std::decay_t<Args>;
            if constexpr (SequentialContainer<DecayedArg> ||
                          AssociativeContainer<DecayedArg>) {
              ensureContainerRegistered<DecayedArg>();
            }
          }(),
          ...);

      methodInfo.setParameterTypes(
          {&typeid(PhTypeTraits::get_reflected_type_t<std::decay_t<Args>>)...});
    }

    methodInfo.setInvoke(
        [funcPtr](void *, PhVariant *args, size_t) -> PhVariant {
          if constexpr (sizeof...(Args) == 0) {
            if constexpr (std::is_void_v<RetType>) {
              funcPtr();
              return PhVariant();
            } else {
              return resultToVariant(funcPtr());
            }
          } else {
            return [&]<size_t... Is>(std::index_sequence<Is...>) {
              if constexpr (std::is_void_v<RetType>) {
                funcPtr(getArgumentFromVariant<Args>(args[Is])...);
                return PhVariant();
              } else {
                return resultToVariant(
                    funcPtr(getArgumentFromVariant<Args>(args[Is])...));
              }
            }(std::index_sequence_for<Args...>{});
          }
        });

    _typeInfo->addMethod(std::move(methodInfo));
    return *this;
  }

  template <typename Base> PhType &base_class() {
    static_assert(std::is_base_of_v<Base, T>, "Invalid base class");

    PhTypeInfo *baseType = PhTypeRegistry::getType<Base>();
    if (!baseType) {
      baseType =
          PhTypeRegistry::registerType<Base>(PhTypeTraits::typeNameOf<Base>());
    }

    PhTypeRegistry::registerInheritance(_typeInfo, baseType);

    PhBaseClassInfo baseInfo;
    baseInfo.setType(baseType);
    baseInfo.setCastFunction([](void *derived) -> void * {
      return static_cast<Base *>(static_cast<T *>(derived));
    });

    _typeInfo->addBaseClass(std::move(baseInfo));
    return *this;
  }

  template <typename RetType> PhType &singleton_instance(RetType (*funcPtr)()) {
    _typeInfo->setSingletonInstanceGetter([funcPtr]() -> PhVariant {
      if constexpr (std::is_reference_v<RetType>) {
        using BaseType = std::remove_reference_t<RetType>;
        BaseType &ref = funcPtr();
        return PhVariant(std::shared_ptr<BaseType>(&ref, [](BaseType *) {}));
      } else if constexpr (std::is_pointer_v<RetType>) {
        auto *ptr = funcPtr();
        using BaseType = std::remove_pointer_t<RetType>;
        return PhVariant(std::shared_ptr<BaseType>(ptr, [](BaseType *) {}));
      } else {
        return PhVariant(funcPtr());
      }
    });
    return *this;
  }

  PhType &metadata(std::string_view key, PhVariant value) {
    _typeInfo->addMetadata(key, std::move(value));
    return *this;
  }

  PhType &meta(std::string_view key, PhVariant value) {
    if (_typeInfo->getPropertyCount() > 0) {
      auto *lastProp =
          _typeInfo->getPropertyAt(_typeInfo->getPropertyCount() - 1);
      if (lastProp)
        lastProp->addMetadata(key, value);
    }
    return *this;
  }

  PhType &defaults(std::initializer_list<PhVariant> defaults) {
#ifdef PH_PLATFORM_WINDOWS
    if (_typeInfo->getMethodCount() > 0) {
      PhMethodInfo *lastMethod =
          _typeInfo->getMethodAt(_typeInfo->getMethodCount() - 1);
      if (lastMethod) {
        lastMethod->setDefaultArguments(defaults);
        return *this;
      }
    }

    if (_typeInfo->getConstructorCount() > 0) {
      PhConstructorInfo *lastCtor =
          _typeInfo->getConstructorAt(_typeInfo->getConstructorCount() - 1);
      if (lastCtor) {
        lastCtor->setDefaultArguments(defaults);
        return *this;
      }
    }
#else
    auto methods = _typeInfo->getMethods();
    if (!methods.empty()) {
      auto &lastMethod = const_cast<PhMethodInfo &>(methods.back());
      lastMethod.setDefaultArguments(defaults);
      return *this;
    }

    auto constructors = _typeInfo->getConstructors();
    if (!constructors.empty()) {
      auto &lastCtor = const_cast<PhConstructorInfo &>(constructors.back());
      lastCtor.setDefaultArguments(defaults);
      return *this;
    }
#endif

    return *this;
  }

  template <typename... Args> static PhInstance<T> create(Args &&...args) {
    std::initializer_list<PhVariant> variant_args = {
        PhVariant(std::forward<Args>(args))...};
    return create(variant_args);
  }

  static PhInstance<T> create() { return create({}); }

  static PhInstance<T> create(std::initializer_list<PhVariant> args) {
    PhTypeInfo *typeInfo = PhTypeRegistry::getType<T>();
    if (!typeInfo) {
      return PhInstance<T>(PhVariant());
    }

    if (typeInfo->isSingleton()) {
      if (args.size() > 0) {
        return PhInstance<T>(PhVariant());
      }
      return PhInstance<T>(typeInfo->getInstance());
    }

    return PhInstance<T>(typeInfo->create(args));
  }

  template <PhVariantContainer Container>
  static PhInstance<T> create(const Container &args) {
    PhTypeInfo *typeInfo = PhTypeRegistry::getType<T>();
    if (!typeInfo) {
      return PhInstance<T>(PhVariant());
    }

    if (typeInfo->isSingleton()) {
      if constexpr (std::ranges::sized_range<Container>) {
        if (std::ranges::size(args) > 0) {
          return PhInstance<T>(PhVariant());
        }
      } else {
        if (std::ranges::begin(args) != std::ranges::end(args)) {
          return PhInstance<T>(PhVariant());
        }
      }
      return PhInstance<T>(typeInfo->getInstance());
    }

    return PhInstance<T>(typeInfo->create(args));
  }

  PhTypeInfo *getTypeInfo() const { return _typeInfo; }
};
