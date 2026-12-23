#include "graph/nodes/data/PhListNodes.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhListValue.hpp"
#include "math/PhExpression.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <optional>
#include <random>
#include <span>
#include <utility>
#include <vector>

namespace {

// A list of more than this is a mistake, made with one large number.
constexpr double kMostItems = 1 << 20;

size_t countOf(const PhVariant &value) {
  const double count = value.isValid() && !value.isNull() ? value.toReal() : 0;
  return count > 0 ? static_cast<size_t>(std::min(count, kMostItems)) : 0;
}

bool isNothing(const PhVariant &value) {
  return !value.isValid() || value.isNull();
}

PhVariant keyOf(const PhVariant &item, const std::string &path) {
  return path.empty() ? item : phValueAt(item, path).value_or(PhVariant());
}

bool contains(const PhValueList &list, const PhVariant &value) {
  return std::ranges::any_of(
      list, [&](const PhVariant &item) { return phSameValue(item, value); });
}

void give(PhGraphNode &node, const char *output, PhVariant value) {
  node.findOutput(output)->setValue(std::move(value));
}
void give(PhGraphNode &node, const char *output, PhValueList items) {
  give(node, output, phListValue(std::move(items)));
}

std::mt19937 &dice() {
  thread_local std::mt19937 generator{std::random_device{}()};
  return generator;
}

} // namespace

// --- Make List ---------------------------------------------------------------

struct PhMakeListNode::Impl {
  int items = 2;
};

PhMakeListNode::PhMakeListNode() : _impl(std::make_unique<Impl>()) {
  setName("Make List");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("1", "any");
  addInput("2", "any");
  addOutput("list", "json");
}

PhMakeListNode::~PhMakeListNode() = default;

int PhMakeListNode::items() const { return _impl->items; }
void PhMakeListNode::setItems(int count) {
  count = std::clamp(count, 1, 64);
  if (_impl->items == count)
    return;
  for (int i = _impl->items; i < count; ++i)
    if (const std::string pin = std::to_string(i + 1); !findInput(pin))
      addInput(pin, "any");
  for (int i = count; i < _impl->items; ++i)
    if (auto *pin = findInput(std::to_string(i + 1)))
      removePort(pin);
  _impl->items = count;
  notifyPropertyChanged("items");
}

void PhMakeListNode::process() {
  PhValueList list;
  for (int i = 0; i < _impl->items; ++i)
    if (const auto *pin = findInput(std::to_string(i + 1));
        pin && !isNothing(pin->value()))
      list.push_back(pin->value());
  give(*this, "list", std::move(list));
}

// --- Number Range ------------------------------------------------------------

PhNumberRangeNode::PhNumberRangeNode() {
  setName("Number Range");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("start", "number")->setValue(0.0);
  addInput("step", "number")->setValue(1.0);
  addInput("count", "number")->setValue(8.0);
  addOutput("list", "json");
}

void PhNumberRangeNode::process() {
  const double start = findInput("start")->value().toReal();
  const double step = findInput("step")->value().toReal();
  PhValueList list(countOf(findInput("count")->value()));
  // Not added up: a long one would drift.
  for (size_t i = 0; i < list.size(); ++i)
    list[i] = PhVariant(start + step * static_cast<double>(i));
  give(*this, "list", std::move(list));
}

// --- List --------------------------------------------------------------------

struct PhListNode::Impl {
  PhListOperation operation = PhListOperation::First;
  std::string key;
};

PhListNode::PhListNode() : _impl(std::make_unique<Impl>()) {
  setName("List");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("list", "any");
  addInput("count", "number")->setValue(1.0);
  addOutput("list", "json");
  addOutput("rest", "json");
}

PhListNode::~PhListNode() = default;

PhListOperation PhListNode::operation() const { return _impl->operation; }
void PhListNode::setOperation(PhListOperation operation) {
  if (_impl->operation == operation)
    return;
  _impl->operation = operation;
  notifyPropertyChanged("operation");
}

const std::string &PhListNode::key() const { return _impl->key; }
void PhListNode::setKey(const std::string &path) {
  if (_impl->key == path)
    return;
  _impl->key = path;
  notifyPropertyChanged("key");
}

void PhListNode::process() {
  PhValueList list = phItemsOf(findInput("list")->value());
  const PhVariant &wanted = findInput("count")->value();
  const size_t count = countOf(wanted);
  const auto split = [&](size_t at) {
    return list.begin() +
           static_cast<std::ptrdiff_t>(std::min(at, list.size()));
  };
  PhValueList made;
  PhValueList rest;

  switch (_impl->operation) {
  case PhListOperation::First:
    made.assign(list.begin(), split(count));
    rest.assign(split(count), list.end());
    break;
  case PhListOperation::Last: {
    const auto at = split(list.size() - std::min(count, list.size()));
    made.assign(at, list.end());
    rest.assign(list.begin(), at);
    break;
  }
  case PhListOperation::Skip:
    made.assign(split(count), list.end());
    rest.assign(list.begin(), split(count));
    break;
  case PhListOperation::EveryNth:
    for (size_t i = 0; i < list.size(); ++i)
      (i % std::max<size_t>(1, count) == 0 ? made : rest)
          .push_back(std::move(list[i]));
    break;
  case PhListOperation::Rotate:
    made = std::move(list);
    if (!made.empty() && !isNothing(wanted)) {
      const double size = static_cast<double>(made.size());
      const double by = std::floor(wanted.toReal());
      const double places = by - size * std::floor(by / size);
      if (std::isfinite(places))
        std::ranges::rotate(made,
                            made.end() - static_cast<std::ptrdiff_t>(places));
    }
    break;
  case PhListOperation::Repeat:
    if (static_cast<double>(list.size()) * static_cast<double>(count) <=
        kMostItems)
      for (size_t i = 0; i < count; ++i)
        made.insert(made.end(), list.begin(), list.end());
    break;
  case PhListOperation::Group:
    for (size_t i = 0; i < list.size(); i += std::max<size_t>(1, count))
      made.push_back(
          phListValue({split(i), split(i + std::max<size_t>(1, count))}));
    break;
  case PhListOperation::Reverse:
    made.assign(list.rbegin(), list.rend());
    break;
  case PhListOperation::Sort:
  case PhListOperation::SortDescending: {
    // Each key is looked up once, and what is equal stays in its order.
    std::vector<std::pair<PhVariant, size_t>> order;
    for (size_t i = 0; i < list.size(); ++i)
      order.emplace_back(keyOf(list[i], _impl->key), i);
    const bool falling = _impl->operation == PhListOperation::SortDescending;
    std::ranges::stable_sort(order, [&](const auto &a, const auto &b) {
      // What is nothing is last either way.
      if (isNothing(a.first) || isNothing(b.first))
        return !isNothing(a.first) && isNothing(b.first);
      return falling ? phCompareValues(b.first, a.first) < 0
                     : phCompareValues(a.first, b.first) < 0;
    });
    for (const auto &[key, at] : order)
      made.push_back(std::move(list[at]));
    break;
  }
  case PhListOperation::Shuffle:
    made = std::move(list);
    std::ranges::shuffle(made, dice());
    break;
  case PhListOperation::Unique: {
    PhValueList keys;
    for (PhVariant &item : list) {
      PhVariant key = keyOf(item, _impl->key);
      if (contains(keys, key)) {
        rest.push_back(std::move(item));
        continue;
      }
      keys.push_back(std::move(key));
      made.push_back(std::move(item));
    }
    break;
  }
  case PhListOperation::Flatten:
    for (PhVariant &item : list)
      if (const auto inner = item.getAs<PhValueList>())
        made.insert(made.end(), inner->begin(), inner->end());
      else
        made.push_back(std::move(item));
    break;
  case PhListOperation::Compact:
    for (PhVariant &item : list)
      if (!isNothing(item))
        made.push_back(std::move(item));
    break;
  }
  give(*this, "list", std::move(made));
  give(*this, "rest", std::move(rest));
}

// --- Combine Lists -----------------------------------------------------------

struct PhCombineListsNode::Impl {
  PhListCombination operation = PhListCombination::Join;
};

PhCombineListsNode::PhCombineListsNode() : _impl(std::make_unique<Impl>()) {
  setName("Combine Lists");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("a", "any");
  addInput("b", "any");
  addOutput("list", "json");
}

PhCombineListsNode::~PhCombineListsNode() = default;

PhListCombination PhCombineListsNode::operation() const {
  return _impl->operation;
}
void PhCombineListsNode::setOperation(PhListCombination operation) {
  if (_impl->operation == operation)
    return;
  _impl->operation = operation;
  notifyPropertyChanged("operation");
}

void PhCombineListsNode::process() {
  const PhValueList a = phItemsOf(findInput("a")->value());
  const PhValueList b = phItemsOf(findInput("b")->value());
  PhValueList made;
  const auto addOnce = [&](const PhVariant &item) {
    if (!contains(made, item))
      made.push_back(item);
  };
  switch (_impl->operation) {
  case PhListCombination::Join:
    made = a;
    made.insert(made.end(), b.begin(), b.end());
    break;
  case PhListCombination::Interleave:
    for (size_t i = 0; i < std::max(a.size(), b.size()); ++i) {
      if (i < a.size())
        made.push_back(a[i]);
      if (i < b.size())
        made.push_back(b[i]);
    }
    break;
  case PhListCombination::Pair:
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
      made.push_back(phListValue({a[i], b[i]}));
    break;
  case PhListCombination::Union:
    std::ranges::for_each(a, addOnce);
    std::ranges::for_each(b, addOnce);
    break;
  case PhListCombination::Intersection:
    for (const PhVariant &item : a)
      if (contains(b, item))
        addOnce(item);
    break;
  case PhListCombination::Difference:
    for (const PhVariant &item : a)
      if (!contains(b, item))
        addOnce(item);
    break;
  }
  give(*this, "list", std::move(made));
}

// --- Edit List ---------------------------------------------------------------

struct PhEditListNode::Impl {
  PhListEdit operation = PhListEdit::Set;
};

PhEditListNode::PhEditListNode() : _impl(std::make_unique<Impl>()) {
  setName("Edit List");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("list", "any");
  addInput("index", "number")->setValue(0.0);
  addInput("value", "any");
  addOutput("list", "json");
}

PhEditListNode::~PhEditListNode() = default;

PhListEdit PhEditListNode::operation() const { return _impl->operation; }
void PhEditListNode::setOperation(PhListEdit operation) {
  if (_impl->operation == operation)
    return;
  _impl->operation = operation;
  notifyPropertyChanged("operation");
}

void PhEditListNode::process() {
  PhValueList list = phItemsOf(findInput("list")->value());
  const PhVariant &value = findInput("value")->value();
  const auto at = phPlaceIn(list.size(), findInput("index")->value());
  const auto place =
      list.begin() + static_cast<std::ptrdiff_t>(at.value_or(list.size()));
  switch (_impl->operation) {
  case PhListEdit::Set:
    if (at)
      *place = value;
    break;
  case PhListEdit::Insert:
    list.insert(place, value);
    break;
  case PhListEdit::Append:
    list.push_back(value);
    break;
  case PhListEdit::Remove:
    if (at)
      list.erase(place);
    break;
  }
  give(*this, "list", std::move(list));
}

// --- List Item ---------------------------------------------------------------

struct PhListItemNode::Impl {
  PhListOutside outside = PhListOutside::Nothing;
};

PhListItemNode::PhListItemNode() : _impl(std::make_unique<Impl>()) {
  setName("List Item");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("list", "any");
  addInput("index", "number")->setValue(0.0);
  addOutput("item", "any");
  addOutput("found", "bool");
}

PhListItemNode::~PhListItemNode() = default;

PhListOutside PhListItemNode::outside() const { return _impl->outside; }
void PhListItemNode::setOutside(PhListOutside outside) {
  if (_impl->outside == outside)
    return;
  _impl->outside = outside;
  notifyPropertyChanged("outside");
}

void PhListItemNode::process() {
  const PhValueList list = phItemsOf(findInput("list")->value());
  const PhVariant &index = findInput("index")->value();
  auto at = phPlaceIn(list.size(), index);
  if (!at && !list.empty() && index.isNumeric() &&
      std::isfinite(index.toReal())) {
    const double size = static_cast<double>(list.size());
    const double wanted = std::floor(index.toReal());
    if (_impl->outside == PhListOutside::Clamp)
      at = wanted < 0 ? 0 : list.size() - 1;
    else if (_impl->outside == PhListOutside::Wrap)
      at = std::min(list.size() - 1,
                    static_cast<size_t>(std::max(
                        0.0, wanted - size * std::floor(wanted / size))));
  }
  give(*this, "item", at ? list[*at] : PhVariant());
  give(*this, "found", PhVariant(at.has_value()));
}

// --- Find in List ------------------------------------------------------------

struct PhFindInListNode::Impl {
  std::string key;
};

PhFindInListNode::PhFindInListNode() : _impl(std::make_unique<Impl>()) {
  setName("Find in List");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("list", "any");
  addInput("value", "any");
  addOutput("index", "number");
  addOutput("item", "any");
  addOutput("count", "number");
  addOutput("found", "bool");
}

PhFindInListNode::~PhFindInListNode() = default;

const std::string &PhFindInListNode::key() const { return _impl->key; }
void PhFindInListNode::setKey(const std::string &path) {
  if (_impl->key == path)
    return;
  _impl->key = path;
  notifyPropertyChanged("key");
}

void PhFindInListNode::process() {
  const PhValueList list = phItemsOf(findInput("list")->value());
  const PhVariant &value = findInput("value")->value();
  int64_t first = -1;
  int64_t count = 0;
  for (size_t i = 0; i < list.size(); ++i)
    if (phSameValue(keyOf(list[i], _impl->key), value)) {
      if (count++ == 0)
        first = static_cast<int64_t>(i);
    }
  give(*this, "index", PhVariant(first));
  give(*this, "item",
       first >= 0 ? list[static_cast<size_t>(first)] : PhVariant());
  give(*this, "count", PhVariant(count));
  give(*this, "found", PhVariant(count > 0));
}

// --- List Statistics ---------------------------------------------------------

PhListStatisticsNode::PhListStatisticsNode() {
  setName("List Statistics");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("list", "any");
  for (const char *output :
       {"count", "sum", "mean", "min", "max", "median", "deviation"})
    addOutput(output, "number");
}

void PhListStatisticsNode::process() {
  const PhValueList list = phItemsOf(findInput("list")->value());
  std::vector<double> numbers;
  for (const PhVariant &item : list)
    if (item.isNumeric() && std::isfinite(item.toReal()))
      numbers.push_back(item.toReal());
  std::ranges::sort(numbers);

  const size_t count = numbers.size();
  double sum = 0.0;
  for (const double number : numbers)
    sum += number;
  const double mean = count ? sum / static_cast<double>(count) : 0.0;
  double squares = 0.0;
  for (const double number : numbers)
    squares += (number - mean) * (number - mean);
  const double median =
      !count      ? 0.0
      : count % 2 ? numbers[count / 2]
                  : (numbers[count / 2 - 1] + numbers[count / 2]) / 2.0;

  give(*this, "count", PhVariant(static_cast<int64_t>(list.size())));
  give(*this, "sum", PhVariant(sum));
  give(*this, "mean", PhVariant(mean));
  give(*this, "min", PhVariant(count ? numbers.front() : 0.0));
  give(*this, "max", PhVariant(count ? numbers.back() : 0.0));
  give(*this, "median", PhVariant(median));
  give(
      *this, "deviation",
      PhVariant(count ? std::sqrt(squares / static_cast<double>(count)) : 0.0));
}

// --- List Formula ------------------------------------------------------------

struct PhListFormulaNode::Impl {
  explicit Impl(PhListFormulaNode *node) : status(node) {}

  std::string text = "x * 2";
  PhExpression expression{text};
  PhListFormulaResult result = PhListFormulaResult::Map;
  PhStatus status;
  // As with an Expression: pins to come back with their wires.
  std::map<std::string, std::shared_ptr<PhGraphPort>> formerPins;

  static bool isItems(const std::string &name) {
    return name == "x" || name == "i" || name == "n";
  }
  std::string error() const {
    if (!expression.error().empty())
      return expression.error();
    if (!expression.references().empty())
      return "@ is for the expression of a property: here, write a name and "
             "wire the value to its pin";
    const auto &names = expression.names();
    return std::ranges::find(names, "list") != names.end()
               ? "list is the input the items come from: call it something else"
               : "";
  }
};

PhListFormulaNode::PhListFormulaNode() : _impl(std::make_unique<Impl>(this)) {
  setName("List Formula");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("list", "any");
  addOutput("list", "json");
  syncPins();
}

PhListFormulaNode::~PhListFormulaNode() = default;

const std::string &PhListFormulaNode::expression() const { return _impl->text; }
void PhListFormulaNode::setExpression(const std::string &expression) {
  if (_impl->text == expression)
    return;
  _impl->text = expression;
  _impl->expression = PhExpression(expression);
  syncPins();
  notifyPropertyChanged("expression");
}

PhListFormulaResult PhListFormulaNode::result() const { return _impl->result; }
void PhListFormulaNode::setResult(PhListFormulaResult result) {
  if (_impl->result == result)
    return;
  _impl->result = result;
  notifyPropertyChanged("result");
}

PhDiagnostic PhListFormulaNode::status() const { return _impl->status.get(); }

void PhListFormulaNode::syncPins() {
  const std::string error = _impl->error();
  if (!error.empty())
    _impl->status.error(error);
  else
    _impl->status.ok("Ready");
  // Half typed: see PhExpressionNode::syncPins.
  if (!error.empty())
    return;
  for (PhGraphPort *port : inputs())
    if (port->drivesProperty().empty() && port->name() != "list")
      _impl->formerPins[port->name()] = detachPort(port);
  for (const std::string &name : _impl->expression.names())
    if (Impl::isItems(name))
      continue;
    else if (auto former = _impl->formerPins.extract(name))
      addPort(std::move(former.mapped()));
    else
      addInput(name, "any");
}

void PhListFormulaNode::process() {
  if (!_impl->error().empty())
    return;
  const PhValueList list = phItemsOf(findInput("list")->value());
  const std::vector<std::string> &names = _impl->expression.names();
  std::vector<PhExpressionValue> given(names.size());
  size_t item = names.size();
  size_t index = names.size();
  for (size_t i = 0; i < names.size(); ++i) {
    if (names[i] == "x")
      item = i;
    else if (names[i] == "i")
      index = i;
    else if (names[i] == "n")
      given[i] = PhExpressionValue(static_cast<double>(list.size()));
    else {
      const auto *pin = findInput(names[i]);
      const auto value =
          PhExpressionValue::from(pin ? pin->value() : PhVariant());
      if (!value) {
        _impl->status.error(
            std::format("{} is not a number or a vector of up to 4", names[i]));
        return;
      }
      given[i] = *value;
    }
  }

  PhValueList made;
  for (size_t i = 0; i < list.size(); ++i) {
    if (item < given.size()) {
      const auto value = PhExpressionValue::from(list[i]);
      if (!value) {
        _impl->status.error(
            std::format("Item {} is not a number or a vector of up to 4", i));
        return;
      }
      given[item] = *value;
    }
    if (index < given.size())
      given[index] = PhExpressionValue(static_cast<double>(i));
    std::string why;
    const auto result = _impl->expression.evaluate(given, &why);
    if (!result) {
      _impl->status.error(std::format("Item {}: {}", i, why));
      return;
    }
    if (_impl->result == PhListFormulaResult::Map)
      made.push_back(result->toVariant());
    else if (std::ranges::any_of(
                 std::span(result->v).first(static_cast<size_t>(result->width)),
                 [](double number) { return number != 0.0; }))
      made.push_back(list[i]);
  }
  _impl->status.ok("Ready");
  give(*this, "list", std::move(made));
}

// --- Collect -----------------------------------------------------------------

struct PhCollectNode::Impl {
  int size = 8;
  PhCollect collect = PhCollect::Groups;
  PhValueList items;
  uint64_t seenIn = 0;
  uint64_t seenReset = 0;
};

PhCollectNode::PhCollectNode() : _impl(std::make_unique<Impl>()) {
  setName("Collect");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addExecInput("reset");
  addInput("value", "any");
  addOutput("list", "json");
  addOutput("count", "number");
  addExecOutput("out");
  addExecOutput("full");
}

PhCollectNode::~PhCollectNode() = default;

int PhCollectNode::size() const { return _impl->size; }
void PhCollectNode::setSize(int count) {
  count = std::clamp(count, 0, static_cast<int>(kMostItems));
  if (_impl->size == count)
    return;
  _impl->size = count;
  notifyPropertyChanged("size");
}

PhCollect PhCollectNode::collect() const { return _impl->collect; }
void PhCollectNode::setCollect(PhCollect collect) {
  if (_impl->collect == collect)
    return;
  _impl->collect = collect;
  notifyPropertyChanged("collect");
}

void PhCollectNode::process() {
  PhValueList &items = _impl->items;
  const uint64_t reset = findInput("reset")->revision();
  const uint64_t in = findInput("in")->revision();
  const bool resets = std::exchange(_impl->seenReset, reset) != reset;
  const bool takes = std::exchange(_impl->seenIn, in) != in;
  if (!resets && !takes)
    return;
  if (resets)
    items.clear();

  const size_t size = _impl->size > 0 ? static_cast<size_t>(_impl->size)
                                      : static_cast<size_t>(kMostItems);
  bool full = false;
  if (takes) {
    // A full group was shown until now.
    if (_impl->collect == PhCollect::Groups && _impl->size > 0 &&
        items.size() >= size)
      items.clear();
    items.push_back(findInput("value")->value());
    if (items.size() > size)
      items.erase(items.begin(),
                  items.end() - static_cast<std::ptrdiff_t>(size));
    full = _impl->size > 0 && items.size() >= size;
  }
  give(*this, "list", items);
  give(*this, "count", PhVariant(static_cast<int64_t>(items.size())));
  if (takes)
    trigger("out");
  if (full)
    trigger("full");
}

void PhCollectNode::onStart() {
  PhGraphNode::onStart();
  _impl->items.clear();
  _impl->seenIn = findInput("in")->revision();
  _impl->seenReset = findInput("reset")->revision();
}

// --- Count Values ------------------------------------------------------------

struct PhCountValuesNode::Impl {
  struct Seen {
    PhVariant value;
    int64_t times = 0;
  };
  std::vector<Seen> seen; // in the order a sorted list has
  int64_t total = 0;
  uint64_t seenIn = 0;
  uint64_t seenReset = 0;

  // Where it is, or would be, and whether it is there. Of values that no order
  // tells apart there may be several.
  std::pair<std::vector<Seen>::iterator, bool> find(const PhVariant &value) {
    const auto range = std::ranges::equal_range(
        seen, value,
        [](const PhVariant &a, const PhVariant &b) {
          return phCompareValues(a, b) < 0;
        },
        &Seen::value);
    const auto at = std::ranges::find_if(range, [&](const Seen &each) {
      return phSameValue(each.value, value);
    });
    return {at, at != range.end()};
  }
};

PhCountValuesNode::PhCountValuesNode() : _impl(std::make_unique<Impl>()) {
  setName("Count Values");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addExecInput("reset");
  addInput("value", "any");
  addOutput("times", "number");
  addOutput("total", "number");
  addOutput("most", "any");
  addOutput("values", "json");
  addOutput("counts", "json");
  addExecOutput("out");
}

PhCountValuesNode::~PhCountValuesNode() = default;

void PhCountValuesNode::process() {
  Impl &s = *_impl;
  const uint64_t reset = findInput("reset")->revision();
  const uint64_t in = findInput("in")->revision();
  const bool resets = std::exchange(s.seenReset, reset) != reset;
  const bool takes = std::exchange(s.seenIn, in) != in;
  if (!resets && !takes)
    return;
  if (resets) {
    s.seen.clear();
    s.total = 0;
  }
  const PhVariant &value = findInput("value")->value();
  auto [at, isThere] = s.find(value);
  if (takes && !isNothing(value) && (isThere || s.seen.size() < kMost)) {
    if (!isThere)
      at = s.seen.insert(at, {value, 0});
    isThere = true;
    ++at->times;
    ++s.total;
  }
  give(*this, "times", PhVariant(isThere ? at->times : int64_t{0}));
  give(*this, "total", PhVariant(s.total));

  PhValueList values, counts;
  for (const Impl::Seen &each : s.seen) {
    values.push_back(each.value);
    counts.emplace_back(each.times);
  }
  // The first of those that came as often as each other.
  const auto most = std::ranges::max_element(s.seen, {}, &Impl::Seen::times);
  give(*this, "most", most == s.seen.end() ? PhVariant() : most->value);
  give(*this, "values", std::move(values));
  give(*this, "counts", std::move(counts));
  if (takes)
    trigger("out");
}

void PhCountValuesNode::onStart() {
  PhGraphNode::onStart();
  _impl->seen.clear();
  _impl->total = 0;
  _impl->seenIn = findInput("in")->revision();
  _impl->seenReset = findInput("reset")->revision();
}

PH_REGISTRATION {
  PhType<PhMakeListNode>("MakeListNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Make List")
      .typeMeta(PhMeta::Description,
                "Its inputs as a list. One that has nothing is left out.")
      .property("items", &PhMakeListNode::items, &PhMakeListNode::setItems)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 64)
      .meta(PhMeta::Description, "How many inputs it has.");

  PhType<PhNumberRangeNode>("NumberRangeNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Number Range")
      .typeMeta(PhMeta::Description,
                "A list of numbers: count of them from start on, each a step "
                "from the one before.");

  PhEnum<PhListOperation>("ListOperation")
      .module("Graph")
      .value("First", PhListOperation::First)
      .value("Last", PhListOperation::Last)
      .value("Skip", PhListOperation::Skip)
      .value("EveryNth", PhListOperation::EveryNth)
      .value("Rotate", PhListOperation::Rotate)
      .value("Repeat", PhListOperation::Repeat)
      .value("Group", PhListOperation::Group)
      .value("Reverse", PhListOperation::Reverse)
      .value("Sort", PhListOperation::Sort)
      .value("SortDescending", PhListOperation::SortDescending)
      .value("Shuffle", PhListOperation::Shuffle)
      .value("Unique", PhListOperation::Unique)
      .value("Flatten", PhListOperation::Flatten)
      .value("Compact", PhListOperation::Compact);
  PhType<PhListNode>("ListNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "List")
      .typeMeta(PhMeta::Description,
                "Another list made of one: part of it, in another order, in "
                "groups. rest has the items that were left out.")
      .property("operation", &PhListNode::operation, &PhListNode::setOperation)
      .meta(PhMeta::Description,
            "First, Last, Skip and EveryNth go by count, as do Rotate, Repeat "
            "and Group. Unique has each value once, Flatten the items of the "
            "lists in it, Compact all but what is nothing.")
      .property("key", &PhListNode::key, &PhListNode::setKey)
      .meta(PhMeta::Description,
            "What of each item Sort and Unique go by, when the items are "
            "objects or lists: a path such as name or position[0]. Empty is "
            "the item itself.");

  PhEnum<PhListCombination>("ListCombination")
      .module("Graph")
      .value("Join", PhListCombination::Join)
      .value("Interleave", PhListCombination::Interleave)
      .value("Pair", PhListCombination::Pair)
      .value("Union", PhListCombination::Union)
      .value("Intersection", PhListCombination::Intersection)
      .value("Difference", PhListCombination::Difference);
  PhType<PhCombineListsNode>("CombineListsNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Combine Lists")
      .typeMeta(PhMeta::Description, "One list made of two.")
      .property("operation", &PhCombineListsNode::operation,
                &PhCombineListsNode::setOperation)
      .meta(PhMeta::Description,
            "Join has a and then b, Interleave one of each by turns, Pair a "
            "list of two for each place. Union, Intersection and Difference "
            "have each value once: of either, of both, of a without b.");

  PhEnum<PhListEdit>("ListEdit")
      .module("Graph")
      .value("Set", PhListEdit::Set)
      .value("Insert", PhListEdit::Insert)
      .value("Append", PhListEdit::Append)
      .value("Remove", PhListEdit::Remove);
  PhType<PhEditListNode>("EditListNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Edit List")
      .typeMeta(PhMeta::Description,
                "A list with one item set, inserted, appended or removed. An "
                "index below 0 counts from the end.")
      .property("operation", &PhEditListNode::operation,
                &PhEditListNode::setOperation);

  PhEnum<PhListOutside>("ListOutside")
      .module("Graph")
      .value("Nothing", PhListOutside::Nothing)
      .value("Clamp", PhListOutside::Clamp)
      .value("Wrap", PhListOutside::Wrap);
  PhType<PhListItemNode>("ListItemNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "List Item")
      .typeMeta(PhMeta::Description,
                "The item of a list at an index, 0 being the first and -1 the "
                "last.")
      .property("outside", &PhListItemNode::outside,
                &PhListItemNode::setOutside)
      .meta(PhMeta::Description,
            "What an index beyond the list gives: nothing, the item at that "
            "end, or round again from the other.");

  PhType<PhFindInListNode>("FindInListNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Find in List")
      .typeMeta(PhMeta::Description,
                "The first item of a list that is the value, its index (-1 for "
                "none), and how many there are.")
      .property("key", &PhFindInListNode::key, &PhFindInListNode::setKey)
      .meta(PhMeta::Description,
            "What of each item is to be the value: a path such as id. Empty is "
            "the item itself.");

  PhType<PhListStatisticsNode>("ListStatisticsNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "List Statistics")
      .typeMeta(PhMeta::Description,
                "How many items a list has, and the sum, mean, smallest, "
                "largest, median and standard deviation of the numbers in it.");

  PhEnum<PhListFormulaResult>("ListFormulaResult")
      .module("Graph")
      .value("Map", PhListFormulaResult::Map)
      .value("Keep", PhListFormulaResult::Keep);
  PhType<PhListFormulaNode>("ListFormulaNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "List Formula")
      .typeMeta(PhMeta::Description,
                "A formula worked out for each item of a list, at once: x is "
                "the item, i its index and n how many there are. Any other "
                "name becomes an input.")
      .property("expression", &PhListFormulaNode::expression,
                &PhListFormulaNode::setExpression)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "As in an Expression, such as x * gain + i. The items are numbers, "
            "or vectors of up to 4.")
      .property("result", &PhListFormulaNode::result,
                &PhListFormulaNode::setResult)
      .meta(PhMeta::Description,
            "Map gives what the formula makes of each item. Keep gives the "
            "items it is true for, such as x > 0.5.")
      .readOnlyProperty("status", &PhListFormulaNode::status)
      .meta(PhMeta::Description, "Whether it can be worked out as it is.");

  PhEnum<PhCollect>("Collect")
      .module("Graph")
      .value("Groups", PhCollect::Groups)
      .value("Latest", PhCollect::Latest);
  PhType<PhCollectNode>("CollectNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Description,
                "A list of the values that come one after another, one with "
                "each pulse of in.")
      .property("size", &PhCollectNode::size, &PhCollectNode::setSize)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How many fill it: full then fires. 0 takes them all until reset.")
      .property("collect", &PhCollectNode::collect, &PhCollectNode::setCollect)
      .meta(PhMeta::Description,
            "Groups starts a new list once it is full. Latest always has the "
            "last ones, and is full with each from then on.");

  PhType<PhCountValuesNode>("CountValuesNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Count Values")
      .typeMeta(PhMeta::Description,
                "How often each value has come, one with each pulse of in: how "
                "many times this one, the one that came most, and a list of "
                "all of them with a list of how many times each did.");
}
