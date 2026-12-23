#include "graph/nodes/data/PhDictionaryNodes.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhListValue.hpp"
#include "graph/run/PhGraphParameterPorts.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <utility>

namespace {

bool isNothing(const PhVariant &value) {
  return !value.isValid() || value.isNull();
}

void give(PhGraphNode &node, const char *output, PhVariant value) {
  node.findOutput(output)->setValue(std::move(value));
}

// What the lines declare that is a value.
std::vector<PhGraphParameter> declared(const std::vector<std::string> &lines) {
  auto members = phGraphParameters(lines);
  std::erase_if(members, [](const auto &each) { return each.isExec(); });
  return members;
}

PhValueObject merged(PhValueObject a, const PhValueObject &b, bool deep) {
  for (const auto &[name, value] : b) {
    PhVariant &member = a[name];
    const auto old = member.getAs<PhValueObject>();
    const auto with = value.getAs<PhValueObject>();
    member =
        deep && old && with ? phObjectValue(merged(*old, *with, true)) : value;
  }
  return a;
}

} // namespace

// --- Make Dictionary ---------------------------------------------------------

struct PhMakeDictionaryNode::Impl {
  std::vector<std::string> lines;
  std::vector<PhGraphParameter> members;
};

PhMakeDictionaryNode::PhMakeDictionaryNode() : _impl(std::make_unique<Impl>()) {
  setName("Make Dictionary");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addOutput("dictionary", "json");
}

PhMakeDictionaryNode::~PhMakeDictionaryNode() = default;

const std::vector<std::string> &PhMakeDictionaryNode::members() const {
  return _impl->lines;
}
void PhMakeDictionaryNode::setMembers(const std::vector<std::string> &lines) {
  if (_impl->lines == lines)
    return;
  _impl->lines = lines;
  _impl->members = declared(lines);
  phSyncParameterPorts(*this, PhGraphPortDirection::Input, _impl->members, {});
  notifyPropertyChanged("members");
}

void PhMakeDictionaryNode::process() {
  PhValueObject made;
  for (const PhGraphParameter &each : _impl->members) {
    const auto *pin = findInput(each.name);
    const PhVariant &value =
        pin && !isNothing(pin->value()) ? pin->value() : each.fallback;
    if (!isNothing(value))
      made[each.name] = value;
  }
  give(*this, "dictionary", phObjectValue(std::move(made)));
}

// --- Dictionary Members ------------------------------------------------------

struct PhDictionaryMembersNode::Impl {
  std::vector<std::string> lines;
  std::vector<PhGraphParameter> members;
};

PhDictionaryMembersNode::PhDictionaryMembersNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Dictionary Members");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("dictionary", "json");
}

PhDictionaryMembersNode::~PhDictionaryMembersNode() = default;

const std::vector<std::string> &PhDictionaryMembersNode::members() const {
  return _impl->lines;
}
void PhDictionaryMembersNode::setMembers(
    const std::vector<std::string> &lines) {
  if (_impl->lines == lines)
    return;
  _impl->lines = lines;
  _impl->members = declared(lines);
  phSyncParameterPorts(*this, PhGraphPortDirection::Output, _impl->members, {});
  notifyPropertyChanged("members");
}

void PhDictionaryMembersNode::process() {
  const PhValueObject from = phMembersOf(findInput("dictionary")->value());
  for (const PhGraphParameter &each : _impl->members)
    if (auto *pin = findOutput(each.name)) {
      const auto found = from.find(each.name);
      pin->setValue(found != from.end() ? found->second : each.fallback);
    }
}

// --- JSON Set ----------------------------------------------------------------

struct PhJsonSetNode::Impl {
  std::string path;
  PhJsonEdit operation = PhJsonEdit::Set;
};

PhJsonSetNode::PhJsonSetNode() : _impl(std::make_unique<Impl>()) {
  setName("JSON Set");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("json", "json");
  addInput("value", "any");
  addOutput("json", "json");
  addOutput("done", "bool");
}

PhJsonSetNode::~PhJsonSetNode() = default;

const std::string &PhJsonSetNode::path() const { return _impl->path; }
void PhJsonSetNode::setPath(const std::string &path) {
  if (_impl->path == path)
    return;
  _impl->path = path;
  notifyPropertyChanged("path");
}

PhJsonEdit PhJsonSetNode::operation() const { return _impl->operation; }
void PhJsonSetNode::setOperation(PhJsonEdit operation) {
  if (_impl->operation == operation)
    return;
  _impl->operation = operation;
  notifyPropertyChanged("operation");
}

void PhJsonSetNode::process() {
  PhVariant json = findInput("json")->value();
  if (json.isString())
    json = phValueFromJson(json.toString()).value_or(json);
  const PhVariant &value = findInput("value")->value();
  std::optional<PhVariant> made;
  switch (_impl->operation) {
  case PhJsonEdit::Set:
    made = phValueWith(json, _impl->path, value);
    break;
  case PhJsonEdit::Remove:
    made = phValueWithout(json, _impl->path);
    break;
  case PhJsonEdit::Append: {
    const PhVariant there = phValueAt(json, _impl->path).value_or(PhVariant());
    const auto list = there.getAs<PhValueList>();
    if (!list && !isNothing(there))
      break;
    PhValueList longer = list ? *list : PhValueList();
    longer.push_back(value);
    made = phValueWith(json, _impl->path, phListValue(std::move(longer)));
    break;
  }
  }
  give(*this, "done", PhVariant(made.has_value()));
  give(*this, "json", made ? std::move(*made) : json);
}

// --- Merge Dictionaries ------------------------------------------------------

struct PhMergeDictionariesNode::Impl {
  bool deep = false;
};

PhMergeDictionariesNode::PhMergeDictionariesNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Merge Dictionaries");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("a", "json");
  addInput("b", "json");
  addOutput("dictionary", "json");
}

PhMergeDictionariesNode::~PhMergeDictionariesNode() = default;

bool PhMergeDictionariesNode::deep() const { return _impl->deep; }
void PhMergeDictionariesNode::setDeep(bool deep) {
  if (_impl->deep == deep)
    return;
  _impl->deep = deep;
  notifyPropertyChanged("deep");
}

void PhMergeDictionariesNode::process() {
  give(
      *this, "dictionary",
      phObjectValue(merged(phMembersOf(findInput("a")->value()),
                           phMembersOf(findInput("b")->value()), _impl->deep)));
}

// --- Dictionary to Lists, Lists to Dictionary --------------------------------

PhDictionaryToListsNode::PhDictionaryToListsNode() {
  setName("Dictionary to Lists");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("dictionary", "json");
  addOutput("names", "json");
  addOutput("values", "json");
  addOutput("count", "number");
}

void PhDictionaryToListsNode::process() {
  PhValueList names;
  PhValueList values;
  for (const auto &[name, value] :
       phMembersOf(findInput("dictionary")->value())) {
    names.emplace_back(name);
    values.push_back(value);
  }
  give(*this, "count", PhVariant(static_cast<int64_t>(names.size())));
  give(*this, "names", phListValue(std::move(names)));
  give(*this, "values", phListValue(std::move(values)));
}

PhListsToDictionaryNode::PhListsToDictionaryNode() {
  setName("Lists to Dictionary");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("names", "any");
  addInput("values", "any");
  addOutput("dictionary", "json");
}

void PhListsToDictionaryNode::process() {
  const PhValueList names = phItemsOf(findInput("names")->value());
  const PhValueList values = phItemsOf(findInput("values")->value());
  PhValueObject made;
  for (size_t i = 0; i < std::min(names.size(), values.size()); ++i)
    if (const std::string name = phValueText(names[i]); !name.empty())
      made[name] = values[i];
  give(*this, "dictionary", phObjectValue(std::move(made)));
}

PH_REGISTRATION {
  PhType<PhMakeDictionaryNode>("MakeDictionaryNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Make Dictionary")
      .typeMeta(PhMeta::Description,
                "Values by their names: each member is an input. One that has "
                "nothing is left out.")
      .property("members", &PhMakeDictionaryNode::members,
                &PhMakeDictionaryNode::setMembers)
      .meta(PhMeta::Description,
            "One a line, as in \"speed\" or \"speed (number) = 1\".");

  PhType<PhDictionaryMembersNode>("DictionaryMembersNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Dictionary Members")
      .typeMeta(PhMeta::Description,
                "Several members of a dictionary at once, each at an output of "
                "its name. JSON Get reads one, by a path.")
      .property("members", &PhDictionaryMembersNode::members,
                &PhDictionaryMembersNode::setMembers)
      .meta(PhMeta::Description,
            "One a line, as in \"speed\" or \"speed (number) = 1\": what "
            "follows the = is given when the dictionary has none.");

  PhEnum<PhJsonEdit>("JsonEdit")
      .module("Graph")
      .value("Set", PhJsonEdit::Set)
      .value("Append", PhJsonEdit::Append)
      .value("Remove", PhJsonEdit::Remove);
  PhType<PhJsonSetNode>("JsonSetNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "JSON Set")
      .typeMeta(PhMeta::Description,
                "A json value with what is at a path set, added to or removed: "
                "a member of a dictionary, an item of a list, however deep.")
      .property("path", &PhJsonSetNode::path, &PhJsonSetNode::setPath)
      .meta(PhMeta::Description,
            "Keys between dots, an item as [n]: rows[0].zone. A dictionary "
            "the path goes through is made when it is not there.")
      .property("operation", &PhJsonSetNode::operation,
                &PhJsonSetNode::setOperation)
      .meta(PhMeta::Description, "Append adds the value to the list there.");

  PhType<PhMergeDictionariesNode>("MergeDictionariesNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Merge Dictionaries")
      .typeMeta(PhMeta::Description,
                "What is in either of two dictionaries. What both have is as b "
                "has it.")
      .property("deep", &PhMergeDictionariesNode::deep,
                &PhMergeDictionariesNode::setDeep)
      .meta(PhMeta::Description,
            "Merge the dictionaries both have by one name as well, rather than "
            "take the one of b.");

  PhType<PhDictionaryToListsNode>("DictionaryToListsNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Dictionary to Lists")
      .typeMeta(PhMeta::Description,
                "The names in a dictionary and its values, each as a list in "
                "the order of the names.");

  PhType<PhListsToDictionaryNode>("ListsToDictionaryNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Lists to Dictionary")
      .typeMeta(PhMeta::Description,
                "A dictionary of a list of names and a list of values.");
}
