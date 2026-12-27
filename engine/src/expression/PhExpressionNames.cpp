#include "expression/PhExpressionNames.hpp"

#include "core/PhObject.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "graph/PhContainerNode.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/control/PhVariablesResource.hpp"
#include "resource/device/PhControlDeviceResource.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/PhSceneObjectDirectory.hpp"

#include <algorithm>
#include <format>
#include <unordered_map>
#include <vector>

namespace {

bool hasProperty(const PhObject &object, const std::string &name) {
  auto *type = object.typeInfo();
  void *at = const_cast<PhObject *>(&object);
  return type && type->resolveProperty(name, at, &at);
}

// As its type is written, or as the editor labels it.
bool isOfType(const PhTypeInfo *type, std::string_view typeName,
              const std::string &wanted) {
  return typeName == wanted || (type && type->meta(PhMeta::Label) == wanted);
}

} // namespace

PhObject *phPropertyHolder(PhObject &object,
                           const PhExpressionReference &reference) {
  const std::string &property = reference.property;
  if (reference.component.empty() && hasProperty(object, property))
    return &object;
  auto *node = dynamic_cast<PhSceneNode *>(&object);
  if (const auto *component = dynamic_cast<PhComponent *>(&object);
      component && !reference.byId && reference.object == "self") {
    node = component->ownerNode();
    if (node && reference.component.empty() && hasProperty(*node, property))
      return node;
  }
  if (node)
    for (PhComponent *component : node->nodeComponents())
      if (component &&
          (reference.component.empty() ||
           isOfType(component->typeInfo(), component->typeName(),
                    reference.component)) &&
          hasProperty(*component, property))
        return component;
  return nullptr;
}

// A scene, or a graph, as names are looked up in it.
struct PhExpressionNames::World {
  struct Item {
    std::string id;
    std::string name;
    std::string parentId;
    std::string type;
    bool component = false;
    // One of the two it was made from.
    const PhObject *live = nullptr;
    const PhSceneObjectDirectoryEntry *entry = nullptr;

    bool has(const std::string &property) const {
      return live ? hasProperty(*live, property)
                  : entry->propertyValues.contains(property);
    }
  };

  std::string name; // the scene's
  std::vector<Item> items;
  std::unordered_map<std::string, size_t> byId;
  std::unordered_map<std::string, std::vector<size_t>> componentsOf;
  // What `entry` points into.
  std::shared_ptr<const PhSceneObjectDirectory> directory;

  void add(Item item) {
    if (item.component)
      componentsOf[item.parentId].push_back(items.size());
    byId.emplace(item.id, items.size());
    items.push_back(std::move(item));
  }

  const Item *at(const std::string &id) const {
    const auto found = byId.find(id);
    return found == byId.end() ? nullptr : &items[found->second];
  }

  static World of(const PhObject &owner) {
    World world;
    if (const auto *node = dynamic_cast<const PhGraphNode *>(&owner)) {
      if (const PhGraph *graph = node->graph())
        for (const PhGraphNode *each : graph->allNodesRecursive())
          world.add({.id = each->id(),
                     .name = each->name(),
                     .parentId = each->parent() ? each->parent()->id() : "",
                     .type = each->typeName(),
                     .live = each});
      return world;
    }
    const auto *top = dynamic_cast<const PhSceneNode *>(&owner);
    if (const auto *component = dynamic_cast<const PhComponent *>(&owner))
      top = component->ownerNode();
    while (top && top->parentNode())
      top = top->parentNode();
    if (top)
      world.addTree(*top);
    return world;
  }

  void addTree(const PhSceneNode &node) {
    // The editor's own cameras and the like are nobody's to name.
    if (!phIsListed(node) && node.parentNode()) {
      // But for what is put on a part of a model whose parts are not shown.
      if (node.hasFlag(PhNodeFlag::OfModel))
        for (const PhSceneNode *child : node.childNodes())
          addTree(*child);
      return;
    }
    // The top of a scene has no name to go by.
    add({.id = node.id(),
         .name = node.parentNode() ? node.name() : "",
         .parentId =
             node.parentNode() ? phPickedAs(node.parentNode())->id() : "",
         .type = node.typeName(),
         .live = &node});
    for (const PhComponent *component : node.nodeComponents())
      if (component)
        add({.id = component->id(),
             .name = component->name(),
             .parentId = node.id(),
             .type = component->typeName(),
             .component = true,
             .live = component});
    for (const PhSceneNode *child : node.childNodes())
      if (child)
        addTree(*child);
  }

  static World of(const PhSceneBoard::SceneEntry &scene) {
    World world;
    world.name = scene.name;
    world.directory = scene.directory;
    if (scene.directory)
      for (const PhSceneObjectDirectoryEntry &entry : scene.directory->objects)
        if (!entry.hiddenInHierarchy)
          world.add(
              {.id = entry.id,
               .name = entry.name,
               .parentId = entry.parentId,
               .type = entry.typeName,
               .component = entry.objectKind == PhSceneObjectKind::Component,
               .entry = &entry});
    return world;
  }

  // "Slider", "Left/Slider", "Panel/Left/Slider", or any of these after the
  // scene's name. A name may have a / of its own.
  bool isCalled(const Item &item, std::string_view path) const {
    if (item.name.empty())
      return false;
    if (item.name == path)
      return true;
    if (path.size() <= item.name.size() + 1 || !path.ends_with(item.name) ||
        path[path.size() - item.name.size() - 1] != '/')
      return false;
    path.remove_suffix(item.name.size() + 1);
    const Item *parent = at(item.parentId);
    return (!name.empty() && path == name) ||
           (parent && isCalled(*parent, path));
  }

  // The item the property is read from (phPropertyHolder); null for none.
  const Item *holder(const Item &item, const std::string &component,
                     const std::string &property) const {
    if (component.empty() && item.has(property))
      return &item;
    if (const auto found = componentsOf.find(item.id);
        found != componentsOf.end())
      for (const size_t index : found->second) {
        const Item &each = items[index];
        if ((component.empty() || isOfType(PhTypeRegistry::findType(each.type),
                                           each.type, component)) &&
            each.has(property))
          return &each;
      }
    return nullptr;
  }
};

struct PhExpressionNames::Impl {
  World own;
  std::vector<World> others;

  // The scene `ownerId` is in is its own, and the rest are others.
  void addBoard(const std::string &ownerId, bool haveOwn) {
    for (const PhSceneBoard::SceneEntry &scene : PhSceneBoard::scenes()) {
      if (!scene.directory)
        continue;
      if (!scene.directory->findObject(ownerId))
        others.push_back(World::of(scene));
      else if (!haveOwn)
        own = World::of(scene);
      else
        own.name = scene.name;
    }
  }

  // Looks in the scenes given. The id, or nothing with `error` saying why;
  // `named` when at least one goes by the name.
  std::string findIn(std::span<const World> worlds,
                     const PhExpressionReference &reference, bool &named,
                     std::string &error) const {
    std::string id;
    int count = 0;
    for (const World &world : worlds)
      for (const World::Item &item : world.items) {
        if (item.component || !world.isCalled(item, reference.object))
          continue;
        named = true;
        if (const World::Item *holder =
                world.holder(item, reference.component, reference.property)) {
          id = holder->id;
          ++count;
        }
      }
    if (count == 1)
      return id;
    if (count > 1)
      error = std::format("{} objects are called {}: say which with what it is "
                          "in, as in @Group/{}.{}",
                          count, reference.object, reference.object,
                          reference.property);
    else if (named)
      error =
          reference.component.empty()
              ? std::format("{} has no property {}", reference.object,
                            reference.property)
              : std::format("{} has no {} with a property {}", reference.object,
                            reference.component, reference.property);
    return {};
  }

  // How `name` is written after the @.
  static std::string written(const std::string &name) {
    const std::string plain = "@" + name;
    const PhExpression read(plain + ".value");
    if (read.references().size() == 1 && read.references()[0].object == name)
      return plain;
    return std::format("@\"{}\"", name);
  }

  // The same among the Variables assets.
  static std::string findVariables(const PhExpressionReference &reference,
                                   bool &named, std::string &error) {
    std::string id;
    int count = 0;
    for (const auto &variables : PhVariablesResource::all())
      if (variables->name() == reference.object) {
        named = true;
        ++count;
        if (reference.component.empty() && variables->has(reference.property))
          id = variables->id();
      }
    if (count > 1) {
      error = std::format("{} Variables assets are called {}", count,
                          reference.object);
      return {};
    }
    if (named && id.empty())
      error = std::format("{} has no variable {}", reference.object,
                          reference.property);
    return id;
  }

  static std::shared_ptr<PhResource> assetOf(const std::string &id) {
    if (auto variables = PhVariablesResource::find(id))
      return variables;
    return PhControlDeviceResource::withId(id);
  }

  // The same among the controllers.
  static std::string findControls(const PhExpressionReference &reference,
                                  bool &named, std::string &error) {
    std::string id;
    int count = 0;
    for (const auto &controls : PhControlDeviceResource::all())
      if (controls->name() == reference.object) {
        named = true;
        ++count;
        if (reference.component.empty() &&
            controls->hasControl(reference.property))
          id = controls->id();
      }
    if (count > 1) {
      error = std::format("{} devices are called {}", count, reference.object);
      return {};
    }
    if (named && id.empty())
      error = std::format("{} has no control {}", reference.object,
                          reference.property);
    return id;
  }

  std::string nameOf(const PhExpressionNames &names,
                     const PhExpressionReference &reference) const {
    const World *world = &own;
    const World::Item *item = own.at(reference.object);
    for (auto it = others.begin(); !item && it != others.end(); ++it) {
      world = &*it;
      item = it->at(reference.object);
    }
    if (!item) {
      const auto asset = assetOf(reference.object);
      if (!asset)
        return {};
      const std::string text = written(asset->name());
      const PhExpression read(text + "." + reference.property);
      std::string error;
      return read.references().size() == 1 &&
                     names.find(read.references()[0], error) == asset->id()
                 ? text
                 : std::string();
    }
    const World::Item *component = item->component ? item : nullptr;
    const World::Item *node = component ? world->at(component->parentId) : item;
    if (!node)
      return {};
    std::string path = node->name;
    for (const World::Item *up = world->at(node->parentId);;
         up = world->at(up->parentId)) {
      for (const bool byType : {false, true}) {
        if (byType && !component)
          continue;
        const std::string text =
            written(path) + (byType ? "#" + component->type : "");
        // Whether it leads back to the same one.
        const PhExpression read(text + "." + reference.property);
        std::string error;
        if (read.references().size() == 1 &&
            names.find(read.references()[0], error) == item->id)
          return text;
      }
      if (!up)
        break;
      if (!up->name.empty())
        path = up->name + "/" + path;
      else if (!world->name.empty())
        path = world->name + "/" + path;
    }
    return {};
  }
};

PhExpressionNames::PhExpressionNames(const PhObject &owner)
    : _impl(std::make_unique<Impl>()) {
  _impl->own = World::of(owner);
  _impl->addBoard(owner.id(), true);
}

PhExpressionNames::PhExpressionNames(const std::string &ownerId)
    : _impl(std::make_unique<Impl>()) {
  _impl->addBoard(ownerId, false);
}

PhExpressionNames::~PhExpressionNames() = default;

std::string PhExpressionNames::find(const PhExpressionReference &reference,
                                    std::string &error) const {
  if (reference.byId)
    return reference.object;
  if (reference.object == "self")
    return {};
  error.clear();
  bool named = false;
  if (const std::string id =
          _impl->findIn({&_impl->own, 1}, reference, named, error);
      !id.empty())
    return id;
  // One of its own by that name is meant, whatever others there are.
  if (!named)
    if (const std::string id =
            _impl->findIn(_impl->others, reference, named, error);
        !id.empty())
      return id;
  if (!named)
    for (const auto &findAsset : {&Impl::findVariables, &Impl::findControls})
      if (const std::string id =
              named ? std::string() : findAsset(reference, named, error);
          !id.empty())
        return id;
  if (error.empty())
    error = std::format("There is no object called {}", reference.object);
  return {};
}

std::string PhExpressionNames::stored(std::string_view text) const {
  if (const auto [sign, rest] = PhObjectExpressions::split(text); !sign.empty())
    return std::format("{} {}", sign, stored(rest));
  std::string result(text);
  const PhExpression expression(text);
  const auto &references = expression.references();
  for (auto it = references.rbegin(); it != references.rend(); ++it) {
    std::string error;
    if (it->byId)
      continue;
    if (const std::string id = find(*it, error); !id.empty())
      result.replace(it->at, it->length, std::format("@[{}]", id));
  }
  return result;
}

std::string PhExpressionNames::shown(std::string_view text) const {
  if (const auto [sign, rest] = PhObjectExpressions::split(text); !sign.empty())
    return std::format("{} {}", sign, shown(rest));
  std::string result(text);
  const PhExpression expression(text);
  const auto &references = expression.references();
  for (auto it = references.rbegin(); it != references.rend(); ++it)
    if (it->byId)
      if (const std::string name = _impl->nameOf(*this, *it); !name.empty())
        result.replace(it->at, it->length, name);
  return result;
}
