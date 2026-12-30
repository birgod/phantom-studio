#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhTreeChanges.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <typeindex>
#include <unordered_map>
#include <vector>

class PhObject;
class PhScene;

// The nodes and components of a kind in a scene, in document order, whether
// they take part or not. Looked for once; after that only what came is looked
// at (PhTreeChanges), as a scene may have thousands of others.
class PH_API PhTreeRoster {
public:
  // Those that are any of `Kinds`, as `T`. Of the root, only what is on it.
  template <typename T, typename... Kinds>
  std::shared_ptr<const std::vector<T *>> of(const PhScene &scene) const {
    return std::static_pointer_cast<const std::vector<T *>>(
        found(scene, typeid(Asked<T, Kinds...>),
              {[](PhObject &object) -> void * {
                 return (dynamic_cast<Kinds *>(&object) || ...)
                            ? dynamic_cast<T *>(&object)
                            : nullptr;
               },
               [](const std::vector<Item> &items) {
                 auto list = std::make_shared<std::vector<T *>>();
                 list->reserve(items.size());
                 for (const Item &item : items)
                   list->push_back(static_cast<T *>(item.as));
                 return std::shared_ptr<const void>(std::move(list));
               }}));
  }

  // One of those `Kind::has(object)` is true of, for whoever goes through them
  // while they come and go. `came` rises from each to the next that is found:
  // what comes after a pass began is above all that were there.
  template <typename T> struct Entry {
    PhRef<T> object;
    uint64_t came = 0;
  };
  template <typename T, typename Kind>
  std::shared_ptr<const std::vector<Entry<T>>>
  entries(const PhScene &scene) const {
    return std::static_pointer_cast<const std::vector<Entry<T>>>(found(
        scene, typeid(Asked<Entry<T>, Kind>),
        {[](PhObject &object) -> void * {
           auto *as = dynamic_cast<T *>(&object);
           return as && Kind::has(*as) ? as : nullptr;
         },
         [](const std::vector<Item> &items) {
           auto list = std::make_shared<std::vector<Entry<T>>>();
           list->reserve(items.size());
           for (const Item &item : items)
             list->push_back({PhRef<T>(static_cast<T *>(item.as)), item.came});
           return std::shared_ptr<const void>(std::move(list));
         }}));
  }

private:
  template <typename...> struct Asked {};
  struct Item {
    PhRef<PhObject> object;
    uint64_t serial = 0;
    void *as = nullptr;
    uint64_t came = 0;
  };
  struct Kind {
    void *(*as)(PhObject &) = nullptr; // null when it is none
    std::shared_ptr<const void> (*listOf)(const std::vector<Item> &) = nullptr;
    std::vector<Item> items;
    std::shared_ptr<const void> list; // null when it is another by now
  };

  std::shared_ptr<const void> found(const PhScene &scene, std::type_index kind,
                                    Kind asked) const;
  void follow(const PhScene &scene) const;
  void fill(const PhScene &scene, Kind &kind) const;

  mutable std::mutex _mutex;
  mutable uint64_t _scene = 0; // PhObject::serial
  mutable uint64_t _until = 0;
  mutable uint64_t _came = 0;
  mutable std::vector<PhTreeChange> _changes;
  // All there are, as long as none came or went.
  mutable std::vector<PhObject *> _objects;
  mutable std::unordered_map<std::type_index, Kind> _kinds;
};