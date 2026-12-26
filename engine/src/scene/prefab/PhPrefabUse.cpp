#include "scene/prefab/PhPrefabUse.hpp"

#include "PhEngine.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectRegistry.hpp"
#include "core/PhRef.hpp"
#include "core/PhString.hpp"
#include "expression/PhExpressionNames.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhNumericValue.hpp"
#include "graph/run/PhGraphDefinition.hpp"
#include "math/PhExpression.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/PhResource.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhPartHolder.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/prefab/PhPrefabRows.hpp"
#include "scene/prefab/PhPrefabServer.hpp"
#include "serialization/PhIdRemap.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <tuple>
#include <utility>

namespace {

using Members = std::map<std::string, PhVariant>;

constexpr uint32_t kMade = static_cast<uint32_t>(PhNodeFlag::OfPrefab) |
                           static_cast<uint32_t>(PhNodeFlag::NotSerializable);
// Of an archive that is given new ids, along with the ones in it.
constexpr const char *kLines = "__controls";

struct Control {
  std::string name;
  std::string object;   // its id
  std::string property; // "text", "position.x", "values[glow]"
  std::string description;
  // Of the object as the prefab has it.
  std::string type = "any";
  PhVariant start;
  std::optional<double> min;
  std::optional<double> max;
  bool isThere = false;
};

// "values[glow]" is one of what a property holds by names, as a timeline has
// it: a value of a graph. The property, and the name; empty for no such thing.
std::pair<std::string, std::string> entryOf(const std::string &property) {
  const size_t open = property.find('[');
  if (open == std::string::npos || !property.ends_with(']'))
    return {property, ""};
  return {property.substr(0, open),
          property.substr(open + 1, property.size() - open - 2)};
}

// "@[id].text" as an object's id and its property.
std::optional<std::pair<std::string, std::string>>
referenceFrom(const std::string &text) {
  const size_t open = text.ends_with(']') ? text.rfind('[') : text.size();
  const std::string entry = open < text.size() ? text.substr(open) : "";
  if (entry == "[]")
    return std::nullopt;
  const PhExpression whole(text.substr(0, open));
  const auto *one = whole.onlyReference();
  if (!one || !one->byId || (!entry.empty() && one->part() >= 0))
    return std::nullopt;
  std::string property = one->property + entry;
  if (one->part() >= 0)
    property += std::string(".") + "xyzw"[one->part()];
  return std::pair(one->object, property);
}

// One line: "title = @[id].text: what it is".
std::optional<Control> controlFrom(const std::string &line) {
  const size_t equals = line.find('=');
  if (equals == std::string::npos)
    return std::nullopt;
  Control control;
  control.name = PhString::trim(line.substr(0, equals));
  const std::string rest(PhString::trim(line.substr(equals + 1)));
  if (control.name.empty())
    return std::nullopt;
  // A name in quotes may have a colon in it.
  for (size_t end = rest.find(':');; end = rest.find(':', end + 1)) {
    if (const auto one = referenceFrom(rest.substr(0, end))) {
      std::tie(control.object, control.property) = *one;
      if (end != std::string::npos)
        control.description = PhString::trim(rest.substr(end + 1));
      return control;
    }
    if (end == std::string::npos)
      return std::nullopt;
  }
}

// A value as a file and the panel have it.
PhVariant plain(PhPropertyInfo &property, const PhVariant &value) {
  if (property.refType()) {
    const auto shared = value.objectRef();
    const auto *object =
        shared
            ? static_cast<const PhObject *>(shared.get())
            : (value.isRawRef() ? static_cast<const PhObject *>(value.rawPtr())
                                : nullptr);
    return PhVariant(object ? object->id() : std::string());
  }
  if (const PhEnumInfo *names = property.enumInfo())
    return PhVariant(names->toString(value.toInt64()));
  if (value.isNumeric() || value.isString())
    return value;
  if (const auto numbers = PhNumericValue::from(value)) {
    if (numbers->count() == 1)
      return PhVariant(numbers->numbers.front());
    return PhVariant(std::make_shared<std::vector<PhVariant>>(
        numbers->numbers.begin(), numbers->numbers.end()));
  }
  return value;
}

std::string kindOf(PhPropertyInfo &property) {
  if (const PhTypeInfo *type = property.refType())
    return type->isDerivedFrom(PhTypeRegistry::getType<PhResource>()) ? "asset"
                                                                      : "node";
  if (property.enumInfo())
    return "text";
  // By the names of a shader graph's values, which a timeline can move.
  static const std::map<std::string, std::string> kinds = {
      {"number", "float"}, {"vec2", "float2"}, {"vec3", "float3"},
      {"string", "text"},  {"image", "any"},   {"tensor", "any"}};
  const std::string name = property.type() ? property.type()->name() : "";
  if (name == "Color")
    return "color";
  if (name == "Vector4f")
    return "float4";
  const std::string kind = phPortDataTypeOf(property.type());
  const auto found = kinds.find(kind);
  return found == kinds.end() ? kind : found->second;
}

PhPropertyInfo *propertyOf(PhObject &object, const std::string &name) {
  void *owner = &object;
  return object.typeInfo() ? object.typeInfo()->resolveProperty(
                                 entryOf(name).first, &object, &owner)
                           : nullptr;
}

// What is known of a value of a graph; nothing while the graph is still to be
// read.
std::optional<PhGraphParameter> parameterOf(PhObject &object,
                                            const std::string &property) {
  const auto [holder, entry] = entryOf(property);
  const PhPropertyInfo *found = propertyOf(object, property);
  if (entry.empty() || !found || !found->states(PhMeta::WidgetSource))
    return std::nullopt;
  const PhVariant described =
      PhPropertyEditSession::read(&object, found->meta(PhMeta::WidgetSource));
  const auto list = described.getAs<std::vector<PhVariant>>();
  if (!list)
    return std::nullopt;
  for (const PhVariant &each : *list) {
    const auto one = each.getAs<Members>();
    if (!one)
      continue;
    const auto text = [&](const char *key) {
      const auto at = one->find(key);
      return at == one->end() ? std::string() : at->second.toString();
    };
    const auto number = [&](const char *key) -> std::optional<double> {
      const auto at = one->find(key);
      return at == one->end() ? std::nullopt
                              : std::optional(at->second.toDouble());
    };
    if (text("name") != entry)
      continue;
    const auto start = one->find("default");
    return PhGraphParameter{.name = entry,
                            .type = text("type"),
                            .description = text("description"),
                            .fallback = start == one->end() ? PhVariant()
                                                            : start->second,
                            .min = number("min"),
                            .max = number("max")};
  }
  return std::nullopt;
}

// What is there; of a value of a graph that nobody gave one, nothing.
PhVariant readOf(PhObject *object, const std::string &property) {
  const auto [holder, entry] = entryOf(property);
  const PhVariant all = PhPropertyEditSession::read(object, holder);
  if (entry.empty())
    return all;
  const auto given = all.getAs<Members>();
  const auto found = given ? given->find(entry) : Members::const_iterator();
  return given && found != given->end() ? found->second : PhVariant();
}

bool writeTo(PhObject *object, const std::string &property,
             const PhVariant &value) {
  const auto [holder, entry] = entryOf(property);
  if (entry.empty())
    return PhPropertyEditSession::applyDirect(object, property, value);
  const PhVariant all = PhPropertyEditSession::read(object, holder);
  const auto given = all.getAs<Members>();
  // A copy: others may hold the one that is there.
  auto changed = std::make_shared<Members>(given ? *given : Members());
  if (const auto numbers = PhNumericValue::from(value);
      numbers && numbers->count() > 1)
    (*changed)[entry] = PhVariant(std::make_shared<std::vector<PhVariant>>(
        numbers->numbers.begin(), numbers->numbers.end()));
  else if (value.isValid())
    (*changed)[entry] = value;
  else
    changed->erase(entry);
  return PhPropertyEditSession::applyDirect(object, holder,
                                            PhVariant(std::move(changed)));
}

// By how many numbers it has, for one whose graph is still to be read.
std::string kindOf(const PhVariant &value) {
  const auto numbers = PhNumericValue::from(value);
  if (!numbers)
    return "any";
  return numbers->count() == 1 ? "float"
                               : std::format("float{}", numbers->count());
}

bool usesPrefab(const PhSceneNode &node, const std::string &path) {
  for (PhComponent *component : node.nodeComponents())
    if (PhPrefabUse *use = component ? PhPrefabUse::of(*component) : nullptr;
        use && use->path() == path)
      return true;
    else if (auto *rows = dynamic_cast<PhPrefabRowsHolder *>(component);
             rows && rows->prefabRows().path() == path)
      return true;
  return std::ranges::any_of(node.childNodes(), [&](const auto *child) {
    return child && usesPrefab(*child, path);
  });
}

PhPrefabServer *server() {
  return PhEngine::instance().findSubsystem<PhPrefabServer>();
}

} // namespace

struct PhPrefabUse::Impl {
  PhComponent &owner;
  std::string path;
  Members values;
  std::vector<std::string> lines;
  std::vector<Control> controls;
  bool isEditing = false;
  std::string contentId;
  PhRef<PhSceneNode> content;
  uint64_t stamp = 0;
  bool isBuilt = false;
  bool isStale = false;
  bool isLetGo = false;
  std::string error;
  std::vector<std::string> missing; // controls of what is not there

  explicit Impl(PhComponent &owner) : owner(owner) {}

  PhPrefabHolder &holder() { return dynamic_cast<PhPrefabHolder &>(owner); }

  void changed(const char *what) { holder().tell(what); }

  void readControls() {
    controls.clear();
    for (const std::string &line : lines)
      if (auto control = controlFrom(line))
        controls.push_back(std::move(*control));
    missing.clear();
    for (Control &control : controls) {
      PhObject *object = PhObjectRegistry::find(control.object).get();
      PhPropertyInfo *property =
          object ? propertyOf(*object, control.property) : nullptr;
      if (!property) {
        missing.push_back(control.name);
        continue;
      }
      control.isThere = true;
      if (!entryOf(control.property).second.empty()) {
        control.start = readOf(object, control.property);
        control.type = kindOf(control.start);
        continue;
      }
      control.type = kindOf(*property);
      control.start = plain(
          *property, PhPropertyEditSession::read(object, control.property));
      if (property->states(PhMeta::Min) && property->states(PhMeta::Max)) {
        control.min = property->meta(PhMeta::Min);
        control.max = property->meta(PhMeta::Max);
      }
      if (control.description.empty())
        control.description = property->meta(PhMeta::Description);
    }
  }

  static void give(const Control &control, PhVariant value) {
    PhObject *object = control.isThere
                           ? PhObjectRegistry::find(control.object).get()
                           : nullptr;
    if (!object)
      return;
    if (!entryOf(control.property).second.empty()) {
      writeTo(object, control.property, value);
      return;
    }
    // A number of a table that is to be read.
    if (control.type == "text" && !value.isString())
      if (const auto *property = propertyOf(*object, control.property);
          !property->enumInfo())
        value = PhVariant(phValueText(value));
    // A list is the first numbers of the vector or colour that is there.
    if (const auto given = PhNumericValue::from(value);
        given && given->count() > 1)
      if (auto now = PhNumericValue::from(
              PhPropertyEditSession::read(object, control.property));
          now && given->count() <= now->count()) {
        std::ranges::copy(given->numbers, now->numbers.begin());
        value = now->toVariant();
      }
    if (!PhPropertyEditSession::applyDirect(object, control.property, value))
      PH_LOG_WARN("Prefab: '{}' cannot be {}", control.name,
                  phValueText(value));
  }
  const PhVariant &wanted(const Control &control) const {
    const auto found = values.find(control.name);
    return found == values.end() ? control.start : found->second;
  }

  // Marks what the prefab made, or makes it nodes as any. What a prefab in it
  // made, rows of one, or a model, stays theirs.
  static void mark(PhSceneNode &node, bool made) {
    node.setFlags(made ? node.flags() | kMade : node.flags() & ~kMade);
    for (PhSceneNode *child : node.childNodes()) {
      const auto components = node.nodeComponents();
      const bool isTheirs = std::ranges::any_of(components, [&](auto *each) {
        if (auto *rows = dynamic_cast<PhPrefabRowsHolder *>(each))
          return rows->prefabRows().made(*child);
        if (auto *part = dynamic_cast<PhPartHolder *>(each))
          return part->madeNode(*child);
        PhPrefabUse *use = each ? PhPrefabUse::of(*each) : nullptr;
        return use && use->content() == child && !use->isEditing();
      });
      if (!isTheirs)
        mark(*child, made);
    }
  }

  void drop() {
    PhSceneNode *made = content.get();
    content = {};
    if (made && made->parentNode())
      if (auto gone = made->parentNode()->takeChildNode(made))
        gone->invalidateTreeRefs();
  }

  void build() {
    isBuilt = true;
    isStale = false;
    PhSceneNode *host = owner.ownerNode();
    PhPrefabServer *prefabs = server();
    error.clear();
    if (path.empty() || !host || !prefabs) {
      drop();
      lines.clear();
      readControls();
      return;
    }
    const auto definition = prefabs->find(path);
    stamp = prefabs->stampOf(path);
    // Gone for now, perhaps: what was made from it stays.
    if (error = definition->error; !error.empty())
      return;
    drop();
    if (isInside(*host, path)) {
      error = path + " has itself inside it, which would never end.";
      return;
    }
    PhArchive archive = definition->root;
    PhArchive told = PhArchive::array();
    for (const std::string &line : definition->controls)
      told.push(PhArchive(line));
    archive[kLines] = std::move(told);
    PhIdRemap::derive(archive, owner.id());
    lines.clear();
    for (const PhArchive &line : archive.find(kLines)->elements())
      lines.push_back(line.asString());
    archive.remove(kLines);

    const PhArchiveRefResolver refs = PhSceneNodeArchive::resolver();
    auto made = PhSceneNodeArchive::createNode(
        archive, refs, [host] { return host->makeNode(""); });
    refs.runDeferred();
    const PhArchive *components = archive.find("components");
    if (!made ||
        (made->componentCount() == 0 && made->absentComponents().empty() &&
         components && components->size() > 0)) {
      error = path + " was made for another kind of scene.";
      return;
    }
    contentId = made->id();
    content = PhRef<PhSceneNode>(made.get());
    mark(*made, true);
    holder().settle(*made);
    readControls();
    for (const Control &control : controls)
      if (values.contains(control.name))
        give(control, wanted(control));
    host->insertChildNode(std::move(made), 0);
  }

  std::string nameFor(const std::string &property) const {
    const auto [holder, entry] = entryOf(property);
    std::string base = entry.empty() ? holder : entry;
    std::ranges::replace(base, '.', ' ');
    std::string name = base;
    for (int n = 2; std::ranges::any_of(
             controls, [&](const auto &each) { return each.name == name; });
         ++n)
      name = std::format("{} {}", base, n);
    return name;
  }
};

PhPrefabUse::PhPrefabUse(PhComponent &owner)
    : _impl(std::make_unique<Impl>(owner)) {}
PhPrefabUse::~PhPrefabUse() = default;

const std::string &PhPrefabUse::path() const { return _impl->path; }

void PhPrefabUse::setPath(const std::string &path) {
  const std::string shorter = path.empty() ? path : PhFilePath::shorten(path);
  if (_impl->path == shorter)
    return;
  _impl->path = shorter;
  _impl->isBuilt = false;
  if (_impl->owner.isLoaded()) {
    _impl->isEditing = false;
    prepare();
  }
  _impl->changed("prefab");
}

PhVariant PhPrefabUse::values() const {
  return PhVariant(std::make_shared<Members>(_impl->values));
}

void PhPrefabUse::setValues(const PhVariant &values) {
  const auto given = values.getAs<Members>();
  const Members before =
      std::exchange(_impl->values, given ? *given : Members());
  if (!_impl->isEditing && _impl->content.get())
    for (const Control &control : _impl->controls) {
      const auto old = before.find(control.name);
      const PhVariant &was = old == before.end() ? control.start : old->second;
      const PhVariant &now = _impl->wanted(control);
      if (!PhReflectionArchive::valueEquals(was, now))
        Impl::give(control, now);
    }
  _impl->changed("values");
}

PhVariant PhPrefabUse::parameters() const {
  std::vector<PhGraphParameter> described;
  for (const Control &control : _impl->controls) {
    if (!control.isThere)
      continue;
    PhGraphParameter one{.name = control.name,
                         .type = control.type,
                         .description = control.description,
                         .fallback = control.start,
                         .min = control.min,
                         .max = control.max};
    // Asked anew each time, for a graph is read after the scene is.
    PhObject *object = PhObjectRegistry::find(control.object).get();
    if (const auto of =
            object ? parameterOf(*object, control.property) : std::nullopt) {
      one.type = of->type;
      one.min = of->min;
      one.max = of->max;
      if (one.description.empty())
        one.description = of->description;
      if (!one.fallback.isValid())
        one.fallback = of->fallback;
    }
    described.push_back(std::move(one));
  }
  return phDescribeParameters(described);
}

std::vector<std::string> PhPrefabUse::controlNames() const {
  std::vector<std::string> names;
  for (const Control &control : _impl->controls)
    if (control.isThere)
      names.push_back(control.name);
  return names;
}

PhDiagnostic PhPrefabUse::status() const {
  if (_impl->path.empty())
    return PhDiagnostic::info("Choose a prefab.");
  if (!_impl->error.empty())
    return PhDiagnostic::error(_impl->error);
  if (!_impl->missing.empty()) {
    std::string names;
    for (const std::string &name : _impl->missing)
      names += (names.empty() ? "" : ", ") + name;
    return PhDiagnostic::warning("What these are of is no longer there: " +
                                 names);
  }
  if (_impl->isEditing)
    return PhDiagnostic::info(
        "Being edited. Save the prefab for all its uses to change.");
  return PhDiagnostic::ok({});
}

bool PhPrefabUse::isEditing() const { return _impl->isEditing; }

void PhPrefabUse::setEditing(bool editing) {
  if (_impl->isEditing == editing)
    return;
  // As it is read from a file, its nodes are still to come.
  if (!_impl->owner.isLoaded()) {
    _impl->isEditing = editing;
    return;
  }
  if (!editing) {
    _impl->isEditing = false;
    _impl->build();
  } else {
    PhSceneNode *made = content();
    if (!made || !_impl->error.empty())
      return;
    // As the prefab has it, not as it is here: that is what is written.
    for (const Control &control : _impl->controls)
      if (_impl->values.contains(control.name))
        Impl::give(control, control.start);
    Impl::mark(*made, false);
    _impl->isEditing = true;
  }
  for (const char *each : {"editing", "exposed", "parameters", "status"})
    _impl->changed(each);
}

std::vector<std::string> PhPrefabUse::controls() const {
  // Of one that is not edited they are the prefab's, not the scene's to save.
  return _impl->isEditing ? _impl->lines : std::vector<std::string>();
}

void PhPrefabUse::setControls(const std::vector<std::string> &lines) {
  if (!_impl->isEditing && _impl->owner.isLoaded())
    return;
  if (_impl->lines == lines)
    return;
  _impl->lines = lines;
  if (!_impl->owner.isLoaded())
    return;
  _impl->readControls();
  for (const char *each : {"exposed", "parameters", "status"})
    _impl->changed(each);
}

std::vector<std::string> PhPrefabUse::shownControls() const {
  // Asked of every use each time the scene is described.
  if (!_impl->isEditing || _impl->lines.empty())
    return {};
  const PhExpressionNames names(_impl->owner);
  std::vector<std::string> shown;
  for (const std::string &line : controls()) {
    const size_t equals = line.find('=');
    const auto control = controlFrom(line);
    if (!control) {
      shown.push_back(line);
      continue;
    }
    const auto [property, entry] = entryOf(control->property);
    std::string text = std::format(
        "{} = {}", PhString::trim(line.substr(0, equals)),
        names.shown(std::format("@[{}].{}", control->object, property)));
    if (!entry.empty())
      text += "[" + entry + "]";
    if (!control->description.empty())
      text += ": " + control->description;
    shown.push_back(std::move(text));
  }
  return shown;
}

void PhPrefabUse::setShownControls(const std::vector<std::string> &lines) {
  const PhExpressionNames names(_impl->owner);
  std::vector<std::string> stored;
  for (const std::string &line : lines) {
    std::string kept = line;
    const size_t equals = line.find('=');
    // What it is of ends at the first colon that leaves a whole reference.
    for (size_t end = line.find(':', equals); equals != std::string::npos;
         end = line.find(':', end + 1)) {
      const std::string said(PhString::trim(
          std::string_view(line).substr(equals + 1, end - equals - 1)));
      const size_t open = said.ends_with(']') ? said.rfind('[') : said.size();
      const std::string of =
          names.stored(said.substr(0, open)) + said.substr(open);
      if (referenceFrom(of)) {
        kept = line.substr(0, equals + 1) + " " + of +
               (end == std::string::npos ? "" : line.substr(end));
        break;
      }
      if (end == std::string::npos)
        break;
    }
    stored.push_back(std::move(kept));
  }
  setControls(stored);
}

bool PhPrefabUse::isLetOut(const std::string &objectId,
                           const std::string &property) const {
  return std::ranges::any_of(_impl->controls, [&](const Control &each) {
    return each.object == objectId && each.property == property;
  });
}

bool PhPrefabUse::canLetOut(PhObject &object, const std::string &property) {
  PhPropertyInfo *found = propertyOf(object, property);
  if (!entryOf(property).second.empty())
    return found && !found->isReadOnly() &&
           (parameterOf(object, property) ||
            PhNumericValue::from(readOf(&object, property)));
  return found && !found->isReadOnly() &&
         PhExpression("@[" + object.id() + "]." + property).onlyReference() &&
         (kindOf(*found) != "any" ||
          PhNumericValue::from(PhPropertyEditSession::read(&object, property)));
}

void PhPrefabUse::letOut(const std::string &objectId,
                         const std::string &property) {
  PhObject *object = PhObjectRegistry::find(objectId).get();
  if (!_impl->isEditing || !object || !canLetOut(*object, property) ||
      isLetOut(objectId, property))
    return;
  std::vector<std::string> longer = _impl->lines;
  longer.push_back(std::format("{} = @[{}].{}", _impl->nameFor(property),
                               objectId, property));
  setControls(longer);
}

void PhPrefabUse::keepIn(const std::string &objectId,
                         const std::string &property) {
  if (!_impl->isEditing)
    return;
  std::vector<std::string> shorter = _impl->lines;
  std::erase_if(shorter, [&](const std::string &line) {
    const auto control = controlFrom(line);
    return control && control->object == objectId &&
           control->property == property;
  });
  setControls(shorter);
}

bool PhPrefabUse::save() {
  PhSceneNode *made = content();
  PhPrefabServer *prefabs = server();
  if (!_impl->isEditing || !made || !prefabs)
    return false;
  PhPrefabDefinition definition;
  definition.path = _impl->path;
  definition.controls = _impl->lines;
  definition.root =
      PhSceneNodeArchive::saveNode(*made, PhSceneNodeArchive::resolver());
  // Where it was put as it was first saved, which here is the node's.
  const auto before = prefabs->find(_impl->path);
  for (auto &[name, value] : definition.root.members())
    if (name != "size" && made->coversTransform(name))
      if (const PhArchive *old = before->root.find(name))
        value = *old;
  if (!prefabs->write(definition)) {
    PH_LOG_WARN("Prefab: {} cannot be written", _impl->path);
    return false;
  }
  setEditing(false);
  return true;
}

PhSceneNode *PhPrefabUse::content() const {
  PhSceneNode *content = _impl->content.get();
  return content && content->parentNode() == _impl->owner.ownerNode() ? content
                                                                      : nullptr;
}

const std::string &PhPrefabUse::contentId() const {
  static const std::string kNone;
  return _impl->isEditing ? _impl->contentId : kNone;
}

void PhPrefabUse::setContentId(const std::string &id) {
  if (!id.empty())
    _impl->contentId = id;
}

void PhPrefabUse::prepare() {
  PhPrefabServer *prefabs = server();
  if (_impl->isEditing) {
    PhSceneNode *host = _impl->owner.ownerNode();
    if (content() || !host)
      return;
    for (PhSceneNode *child : host->childNodes())
      if (child->id() == _impl->contentId)
        _impl->content = PhRef<PhSceneNode>(child);
    // Somebody took it away, and there is nothing left to edit.
    if (!content())
      _impl->isEditing = false;
    else
      _impl->readControls();
    if (_impl->isEditing)
      return;
  }
  if (_impl->isBuilt && !_impl->isStale &&
      (!prefabs || _impl->path.empty() ||
       (prefabs->stampOf(_impl->path) == _impl->stamp &&
        (content() || !_impl->error.empty()))))
    return;
  _impl->build();
  for (const char *each : {"parameters", "status"})
    _impl->changed(each);
}

void PhPrefabUse::renew() {
  if (!_impl->isEditing)
    _impl->isStale = true;
}

void PhPrefabUse::left() {
  if (_impl->isEditing || _impl->isLetGo)
    return;
  _impl->drop();
  _impl->isBuilt = false;
}

void PhPrefabUse::letGo() {
  _impl->isLetGo = true;
  if (PhSceneNode *made = content())
    Impl::mark(*made, false);
}
void PhPrefabUse::takeBack() {
  _impl->isLetGo = false;
  if (PhSceneNode *made = content(); made && !_impl->isEditing)
    Impl::mark(*made, true);
}

PhPrefabUse *PhPrefabUse::of(PhComponent &component) {
  auto *holder = dynamic_cast<PhPrefabHolder *>(&component);
  return holder ? &holder->prefabUse() : nullptr;
}

bool PhPrefabUse::isInside(const PhSceneNode &node, const std::string &path) {
  for (PhSceneNode *up = node.parentNode(); up; up = up->parentNode())
    for (PhComponent *component : up->nodeComponents())
      if (const PhPrefabUse *use = component ? of(*component) : nullptr;
          use && use->path() == path)
        return true;
  return false;
}

PhPrefabUse *PhPrefabUse::around(const PhSceneNode &node) {
  const PhSceneNode *child = &node;
  for (PhSceneNode *parent = node.parentNode(); parent;
       child = parent, parent = parent->parentNode())
    for (PhComponent *component : parent->nodeComponents())
      if (PhPrefabUse *use = of(*component); use && use->content() == child)
        return use;
  return nullptr;
}

void PhPrefabUse::refreshAll(PhScene &scene) {
  std::vector<PhRef<PhObject>> held;
  for (PhObject *object : scene.collectObjects())
    if (dynamic_cast<PhPrefabHolder *>(object) ||
        dynamic_cast<PhPrefabRowsHolder *>(object) ||
        dynamic_cast<PhPartHolder *>(object))
      held.emplace_back(object);
  // One that is made again takes those in it away.
  for (const PhRef<PhObject> &each : held)
    if (auto *holder = dynamic_cast<PhPrefabHolder *>(each.get()))
      holder->prefabUse().prepare();
    else if (auto *rows = dynamic_cast<PhPrefabRowsHolder *>(each.get()))
      rows->prefabRows().prepare();
    else if (auto *part = dynamic_cast<PhPartHolder *>(each.get()))
      part->preparePart();
}

void PhPrefabUse::pose(PhSceneNode &node, const std::string &path) {
  PhPrefabServer *prefabs = server();
  if (!prefabs)
    return;
  const auto definition = prefabs->find(PhFilePath::shorten(path));
  PhArchive pose = PhArchive::object();
  for (const auto &[name, value] : definition->root.members())
    if (node.coversTransform(name) && name != "opacity")
      pose[name] = value;
  PhReflectionArchive::load(&node, node.typeInfo(), pose);
}

bool PhPrefabUse::place(PhSceneNode &node, const std::string &path,
                        const PhVariant &values) {
  PhPrefabServer *prefabs = server();
  const std::string shorter = PhFilePath::shorten(path);
  if (!prefabs || !prefabs->find(shorter)->error.empty())
    return false;
  pose(node, shorter);
  node.setName(
      PhFilePath::toUtf8(PhFilePath::fromUtf8(shorter).filename().stem()));
  for (const char *type : {"PrefabLayerComponent", "PrefabComponent3d"})
    if (auto component = phMakeNodeComponent(type);
        component && node.acceptsComponent(*component)) {
      PhPrefabUse *use = of(*component);
      // Known by the node's id, and so what it shows is.
      component->setId(PhIdRemap::derived(node.id(), "prefab"));
      use->setPath(shorter);
      use->setValues(values);
      node.insertNodeComponent(std::move(component), 0);
      use->prepare();
      return use->_impl->error.empty();
    }
  return false;
}

std::string PhPrefabUse::saveAs(const PhSceneNode &node,
                                const std::string &path) {
  namespace fs = std::filesystem;
  const fs::path wanted = PhFilePath::fromUtf8(path);
  fs::path chosen = wanted;
  std::error_code none;
  PhPrefabServer *prefabs = server();
  for (int n = 2; prefabs && fs::exists(chosen, none); ++n) {
    const std::string shorter = PhFilePath::shorten(PhFilePath::toUtf8(chosen));
    if (prefabs->find(shorter)->controls.empty() && !usesPrefab(node, shorter))
      break;
    chosen = wanted.parent_path() /
             PhFilePath::fromUtf8(
                 std::format("{} {}{}", PhFilePath::toUtf8(wanted.stem()), n,
                             PhFilePath::toUtf8(wanted.extension())));
  }
  const std::string written = PhFilePath::toUtf8(chosen);
  return PhSceneNodeArchive::savePrefab(node, written) ? written
                                                       : std::string();
}
