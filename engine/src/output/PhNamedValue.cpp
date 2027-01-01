#include "output/PhNamedValue.hpp"

#include "PhEngine.hpp"
#include "animation/PhAnimationBinding.hpp"
#include "asset/PhAssetServer.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "core/PhColor.hpp"
#include "core/PhObject.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhString.hpp"
#include "expression/PhExpressionNames.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhNumericValue.hpp"
#include "math/PhExpression.hpp"
#include "network/PhReflectionRpc.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "resource/control/PhSnapshotsResource.hpp"
#include "resource/control/PhVariablesResource.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneNode.hpp"
#include "serialization/PhArchive.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <format>
#include <map>
#include <memory>
#include <utility>

namespace {
using Members = std::map<std::string, PhVariant>;
using List = std::vector<PhVariant>;

constexpr unsigned kAllParts = 0b1111;

// ── What is meant ──────────────────────────────────────────────────────────

struct Meant {
  PhExpressionReference reference;
  std::string key; // of an entry, in brackets after it
};

// The ways to read a name. A person leaves out the quotes an expression needs
// around "Front Light", so each place the name of the object may end is tried.
std::vector<Meant> readingsOf(std::string_view name) {
  if (name.starts_with('@'))
    name.remove_prefix(1);
  std::string key;
  if (name.ends_with(']'))
    if (const size_t open = name.rfind('[');
        open != std::string_view::npos && open > 0) {
      key = name.substr(open + 1, name.size() - open - 2);
      name = name.substr(0, open);
    }
  std::vector<Meant> found;
  const auto add = [&](const std::string &text) {
    const PhExpression read(text);
    if (const auto *reference = read.onlyReference())
      found.push_back({*reference, key});
  };
  add("@" + std::string(name));
  if (name.find('"') != std::string_view::npos)
    return found;
  const size_t component = name.find('#');
  for (size_t i = 1; i < name.size(); ++i)
    if (component == std::string_view::npos ? name[i] == '.' : i == component)
      add(std::format("@\"{}\"{}", name.substr(0, i), name.substr(i)));
  return found;
}

// An asset of the project by its path in the assets folder, with its ending or
// without, by its name, or by its id. Empty with `error` set when there is
// none, or several.
std::string assetCalled(const std::string &name, std::string &error) {
  const auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  if (!assets || name.empty())
    return {};
  constexpr std::string_view kScheme = "assets://";
  const auto insideOf = [&](std::string path) {
    return path.starts_with(kScheme) ? path.substr(kScheme.size()) : path;
  };
  const std::string wanted = insideOf(name);
  std::string called;
  int count = 0;
  for (const std::string &path : assets->assetPaths()) {
    const std::string inside =
        insideOf(PhAssetServer::makeAssetSourcePath(path));
    const std::string bare = inside.ends_with(".asset")
                                 ? inside.substr(0, inside.size() - 6)
                                 : inside;
    const std::string id = assets->assetByPath(path).id;
    if (inside == wanted || bare == wanted || id == name)
      return id;
    if (bare.substr(bare.rfind('/') + 1) == wanted) {
      called = id;
      ++count;
    }
  }
  if (count <= 1)
    return called;
  error = std::format("{} assets are called {}: say which with its folder, as "
                      "in Folder/{}",
                      count, name, name);
  return {};
}

// The object a name is looked up from: anything in the scene will do.
const PhObject *anyIn(const PhScene &scene) {
  if (const auto *root = scene.rootSceneNode())
    return root;
  for (const PhObject *object : scene.collectObjects())
    if (dynamic_cast<const PhGraphNode *>(object))
      return object;
  return nullptr;
}

struct Found {
  Meant meant;
  PhObject *object = nullptr; // that has the property
  PhScene *scene = nullptr;   // null for an asset
  PhVariant asset;            // keeps it open
};

// Nothing with `error` saying why: what came nearest, when several readings
// failed.
std::optional<Found> find(const std::vector<PhScene *> &scenes,
                          const std::string &name, std::string &error) {
  const std::vector<Meant> readings = readingsOf(name);
  if (readings.empty()) {
    error = "it is not a name like Lamp.intensity";
    return std::nullopt;
  }
  const auto failed = [&](const std::string &why, bool isNear) {
    if (!why.empty() && (error.empty() || isNear))
      error = why;
  };
  for (const Meant &meant : readings) {
    for (PhScene *scene : scenes) {
      const PhObject *from = scene ? anyIn(*scene) : nullptr;
      if (!from)
        continue;
      std::string why;
      const std::string id =
          PhExpressionNames(*from).find(meant.reference, why);
      // Of the component, when it is that which has the property.
      if (PhObject *holder = id.empty() ? nullptr : scene->findObjectById(id))
        return Found{meant, holder, scene, {}};
      failed(why, !why.starts_with("There is no object"));
    }
    std::string why;
    const std::string id = assetCalled(meant.reference.object, why);
    failed(why, true);
    if (id.empty())
      continue;
    PhVariant opened = PhAssetServer::resolveReference(id, nullptr, &why);
    auto *object = opened.isValid()
                       ? static_cast<PhObject *>(opened.objectRef().get())
                       : nullptr;
    if (!object) {
      failed(why, true);
      continue;
    }
    const auto *variables = dynamic_cast<PhVariablesResource *>(object);
    if (variables ? variables->has(meant.reference.property)
                  : phPropertyHolder(*object, meant.reference) == object)
      return Found{meant, object, nullptr, std::move(opened)};
    failed(std::format("{} has no {} {}", meant.reference.object,
                       variables ? "variable" : "property",
                       meant.reference.property),
           true);
  }
  if (error.empty())
    error = std::format("there is nothing called {}",
                        readings.front().reference.object);
  return std::nullopt;
}

// ── What it is to be ───────────────────────────────────────────────────────

// Text that says more than text: a number, a truth value, a list, something in
// quotes.
PhVariant plainOf(const std::string &text) {
  bool isRead = false;
  const PhArchive read = PhArchive::fromJson(text, &isRead);
  return isRead && !read.isNull() ? PhReflectionRpc::fromJson(read)
                                  : PhVariant(text);
}

// #rrggbb or #rrggbbaa.
std::optional<PhColor> colorFrom(const std::string &text) {
  const bool isOne =
      (text.size() == 7 || text.size() == 9) && text[0] == '#' &&
      text.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string::npos;
  return isOne ? std::optional(PhColor(text.c_str())) : std::nullopt;
}

std::string textOf(const std::string &text) {
  const PhVariant plain = plainOf(text);
  return plain.isString() ? plain.toString() : text;
}

// Those of `now` that `parts` names become the numbers of `value`, in order.
PhVariant withParts(const PhVariant &now, unsigned parts,
                    const PhVariant &value) {
  auto made = PhNumericValue::from(now);
  const auto given = PhNumericValue::from(value);
  if (!made || !given || value.isString() || value.isBool())
    return {};
  size_t next = 0;
  for (size_t i = 0; i < 4; ++i)
    if (parts & (1u << i)) {
      if (i >= made->count() || next >= given->count())
        return {};
      made->numbers[i] = given->numbers[next++];
    }
  return next == given->count() ? made->toVariant() : PhVariant();
}

// The names a property's entries may have, where its object says so; nothing
// where any will do.
std::optional<std::vector<std::string>> entriesOf(PhObject &object,
                                                  const PhPropertyInfo &info) {
  const PhVariant source = info.meta(PhMeta::WidgetSource);
  if (!source.isString())
    return std::nullopt;
  const auto parameters =
      PhPropertyEditSession::read(&object, source.toString()).getAs<List>();
  if (!parameters)
    return std::nullopt;
  std::vector<std::string> names;
  for (const PhVariant &parameter : *parameters)
    if (const auto members = parameter.getAs<Members>())
      if (const auto name = members->find("name"); name != members->end())
        names.push_back(name->second.toString());
  return names;
}

std::string joined(const std::vector<std::string> &names) {
  std::string text;
  for (const auto &name : names)
    text += (text.empty() ? "" : ", ") + name;
  return text.empty() ? "none" : text;
}

std::string setVariable(const Found &found, const std::string &text,
                        bool isSet) {
  auto &variables = dynamic_cast<PhVariablesResource &>(*found.object);
  const std::string &name = found.meant.reference.property;
  PhVariant wanted = plainOf(text);
  if (found.meant.reference.parts != kAllParts)
    wanted =
        withParts(variables.value(name), found.meant.reference.parts, wanted);
  const PhVariant taken =
      wanted.isValid() ? variables.accepted(name, wanted) : PhVariant();
  const auto kept = phKeptValue(taken);
  if (!kept)
    return std::format("{} is no {}", text, variables.typeOf(name));
  if (!isSet)
    return {};
  // What it starts with, and not only what it is now: a show that goes back to
  // the start of its variables goes back to this.
  Members values;
  if (const auto starts = variables.values().getAs<Members>())
    values = *starts;
  values[name] = *kept;
  variables.setValues(PhVariant(std::make_shared<Members>(std::move(values))));
  return {};
}

// The id of the asset `called`, as a slot for a `type` takes it; empty for none
// at all. `error` is set when there is no such asset.
std::string referenceTo(const std::string &called, PhTypeInfo *type,
                        std::string &error) {
  if (called.empty())
    return {};
  std::string id = assetCalled(called, error);
  if (!error.empty())
    return {};
  const bool isNamed = !id.empty();
  if (!isNamed)
    id = called;
  if (PhAssetServer::resolveReference(id, type, &error).isValid())
    return id;
  if (!isNamed)
    error = std::format("there is no asset called {}", called);
  return {};
}

// A list of assets: all of it, "Red" or ["Red", "Blue"], or the one at `key`.
std::string setReferences(PhObject &object, PhPropertyInfo &info, void *owner,
                          const std::string &key, const std::string &text,
                          bool isSet) {
  bool isRead = false;
  PhArchive names = PhArchive::fromJson(text, &isRead);
  if (!isRead || !names.isArray())
    names = PhArchive::array({textOf(text)});
  std::string error;
  PhArchive ids = PhArchive::array();
  for (const PhArchive &name : names.elements()) {
    if (!name.isString())
      return text + " is no list of assets";
    ids.push(referenceTo(name.asString(), info.elementRefType(), error));
    if (!error.empty())
      return error;
  }
  if (!key.empty()) {
    PhArchive all = PhReflectionRpc::toJson(info, owner);
    double index = 0.0;
    if (PhString::parseDouble(key, index) != key.size() || index < 0.0 ||
        index >= static_cast<double>(all.size()) || ids.size() != 1)
      return std::format("{} has {} entries, from [0] on, and no [{}]",
                         info.name(), all.size(), key);
    all[static_cast<size_t>(index)] = ids[0];
    ids = std::move(all);
  }
  if (isSet)
    PhPropertyEditSession::applyDirect(
        &object, info.name(), PhReflectionRpc::fromJson(ids, info, owner));
  return {};
}

std::string setProperty(const Found &found, const std::string &text,
                        bool isSet) {
  PhObject &object = *found.object;
  const PhExpressionReference &reference = found.meant.reference;
  const std::string &name = reference.property;
  void *owner = &object;
  PhPropertyInfo *info =
      object.typeInfo()->resolveProperty(name, &object, &owner);
  if (!info)
    return std::format("{} has no property {}", object.name(), name);
  if (info->isReadOnly())
    return "it can only be read";
  for (const auto &[driven, entry] : PhObjectExpressions::of(object))
    if (PhObjectExpressions::Target(driven).property == name)
      return "an expression works it out: " + entry.text;

  if (info->elementRefType())
    return setReferences(object, *info, owner, found.meant.key, text, isSet);

  if (!found.meant.key.empty()) {
    if (const auto names = entriesOf(object, *info);
        names && std::ranges::find(*names, found.meant.key) == names->end())
      return std::format("{} has no entry {} (there is {})", name,
                         found.meant.key, joined(*names));
    if (!isSet)
      return {};
    PhVariant wanted = plainOf(text);
    if (text.starts_with('#'))
      if (const auto color = colorFrom(text))
        wanted = PhVariant(std::make_shared<PhColor>(*color));
    PhAnimationBinding binding(std::format("{}[{}]", name, found.meant.key),
                               {});
    binding.resolve(found.scene, [&](const std::string &) { return &object; });
    binding.apply(wanted);
    return binding.read().isValid() ? "" : "it does not take " + text;
  }

  PhVariant wanted;
  const PhVariant now = info->getValue(owner);
  if (info->refType() && !info->meta(PhMeta::Owned)) {
    std::string why;
    const std::string id = referenceTo(textOf(text), info->refType(), why);
    if (!why.empty())
      return why;
    wanted = PhVariant(id);
  } else if (reference.parts != kAllParts) {
    wanted = withParts(now, reference.parts, plainOf(text));
    if (!wanted.isValid())
      return std::format("{} is not as many numbers as it is given to", text);
  } else if (now.isString() && !info->enumInfo())
    wanted = PhVariant(textOf(text));
  else if (info->enumInfo()) {
    const std::string choice = textOf(text);
    const auto number = info->enumInfo()->fromString(choice);
    if (!number)
      return std::format("there is no choice {}", choice);
    wanted = PhVariant(choice);
  } else {
    wanted = plainOf(text);
    // What writes a property leaves it alone for what it cannot be; here
    // somebody is there to be told.
    const bool isNumber = now.isNumeric() && !now.isBool();
    if ((isNumber && (!wanted.isNumeric() || wanted.isBool())) ||
        (now.isBool() && !wanted.isBool()))
      return std::format("{} is no {}", text,
                         isNumber ? "number" : "true or false");
    const auto before = PhNumericValue::from(now);
    if (!isNumber && !now.isBool() && before) {
      if (text.starts_with('#')) {
        const auto color = colorFrom(text);
        if (!color || before->kind != PhNumericValue::Kind::Color)
          return text + " is no value of it";
        wanted = PhVariant(std::make_shared<PhColor>(*color));
      } else {
        // A list of its numbers; of a colour the alpha may be left out.
        const auto given = PhNumericValue::from(wanted);
        auto made = before;
        const size_t count = given ? given->count() : 0;
        if (wanted.isString() || !given ||
            !(count == made->count() ||
              (made->kind == PhNumericValue::Kind::Color && count == 3)))
          return std::format("{} is not a list of {} numbers", text,
                             made->count());
        std::ranges::copy(given->all(), made->numbers.begin());
        wanted = made->toVariant();
      }
    }
  }
  if (!isSet)
    return {};
  return PhPropertyEditSession::applyDirect(&object, name, wanted)
             ? ""
             : "it does not take " + text;
}

std::string go(const std::vector<PhScene *> &scenes, const PhNamedValue &value,
               std::vector<PhVariant> *kept) {
  std::string error;
  auto found = find(scenes, value.name, error);
  if (found)
    try {
      error = dynamic_cast<PhVariablesResource *>(found->object)
                  ? setVariable(*found, value.value, kept != nullptr)
                  : setProperty(*found, value.value, kept != nullptr);
    } catch (const std::exception &thrown) {
      error = thrown.what();
    }
  if (!error.empty())
    return std::format("{}: {}", value.name, error);
  if (kept && found->asset.isValid())
    kept->push_back(std::move(found->asset));
  return {};
}
} // namespace

std::optional<PhNamedValue> PhNamedValue::from(std::string_view text) {
  bool inQuotes = false;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '"')
      inQuotes = !inQuotes;
    if (text[i] != '=' || inQuotes)
      continue;
    PhNamedValue read{std::string(PhString::trim(text.substr(0, i))),
                      std::string(PhString::trim(text.substr(i + 1)))};
    return read.name.empty() ? std::nullopt : std::optional(std::move(read));
  }
  return std::nullopt;
}

std::string PhNamedValues::set(const std::vector<PhScene *> &scenes,
                               const PhNamedValue &value) {
  return go(scenes, value, &_kept);
}

std::string PhNamedValues::whyNot(const std::vector<PhScene *> &scenes,
                                  const PhNamedValue &value) {
  return go(scenes, value, nullptr);
}
