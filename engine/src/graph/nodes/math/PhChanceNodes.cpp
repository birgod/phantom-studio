#include "graph/nodes/math/PhChanceNodes.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhListValue.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <optional>
#include <random>
#include <utility>
#include <vector>

namespace {

// The same everywhere for one seed: what a distribution of the standard
// library makes of a generator is up to each library.
class Dice {
private:
  std::mt19937 _generator;

public:
  explicit Dice(int seed)
      : _generator(seed != 0 ? static_cast<uint32_t>(seed)
                             : std::random_device{}()) {}

  // From 0 up to 1, without it.
  double roll() { return static_cast<double>(_generator()) / 4294967296.0; }
  size_t below(size_t count) {
    return std::min(count - 1,
                    static_cast<size_t>(roll() * static_cast<double>(count)));
  }
};

double numberAt(const PhGraphNode &node, const char *input) {
  const double value = node.findInput(input)->value().toReal();
  return std::isfinite(value) ? value : 0.0;
}

} // namespace

// --- Random Walk -------------------------------------------------------------

struct PhRandomWalkNode::Impl {
  bool whole = false;
  int seed = 0;
  Dice dice{0};
  std::optional<double> value;
  uint64_t seenIn = 0;
  uint64_t seenReset = 0;
};

PhRandomWalkNode::PhRandomWalkNode() : _impl(std::make_unique<Impl>()) {
  setName("Random Walk");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addExecInput("reset");
  addInput("min", "number")->setValue(0.0);
  addInput("max", "number")->setValue(1.0);
  addInput("step", "number")->setValue(0.1);
  addOutput("value", "number");
  addExecOutput("out");
}

PhRandomWalkNode::~PhRandomWalkNode() = default;

bool PhRandomWalkNode::whole() const { return _impl->whole; }
void PhRandomWalkNode::setWhole(bool whole) {
  if (_impl->whole == whole)
    return;
  _impl->whole = whole;
  notifyPropertyChanged("whole");
}

int PhRandomWalkNode::seed() const { return _impl->seed; }
void PhRandomWalkNode::setSeed(int seed) {
  if (_impl->seed == seed)
    return;
  _impl->seed = seed;
  _impl->dice = Dice(seed);
  notifyPropertyChanged("seed");
}

void PhRandomWalkNode::process() {
  const uint64_t reset = findInput("reset")->revision();
  const uint64_t in = findInput("in")->revision();
  if (std::exchange(_impl->seenReset, reset) != reset)
    _impl->value.reset();
  if (std::exchange(_impl->seenIn, in) == in)
    return;

  double low = numberAt(*this, "min");
  double high = numberAt(*this, "max");
  if (high < low)
    std::swap(low, high);
  const double step = std::abs(numberAt(*this, "step"));
  // From the middle on.
  double value = _impl->value.value_or((low + high) / 2.0);
  if (_impl->whole) {
    const double most = std::floor(step);
    value = std::round(value) +
            static_cast<double>(_impl->dice.below(
                static_cast<size_t>(std::min(most, 1e9)) * 2 + 1)) -
            std::min(most, 1e9);
    low = std::ceil(low);
    high = std::max(low, std::floor(high));
  } else {
    value += (_impl->dice.roll() * 2.0 - 1.0) * step;
  }
  // Thrown back at an edge, by as much as it went past: held there it would
  // linger.
  if (value > high)
    value = std::max(low, 2.0 * high - value);
  else if (value < low)
    value = std::min(high, 2.0 * low - value);
  _impl->value = value;
  findOutput("value")->setValue(value);
  trigger("out");
}

void PhRandomWalkNode::onStart() {
  PhGraphNode::onStart();
  _impl->dice = Dice(_impl->seed);
  _impl->value.reset();
  _impl->seenIn = findInput("in")->revision();
  _impl->seenReset = findInput("reset")->revision();
}

// --- Pick --------------------------------------------------------------------

struct PhPickNode::Impl {
  PhPickOrder order = PhPickOrder::Any;
  int seed = 0;
  Dice dice{0};
  std::optional<size_t> last;
  // The ones still to come, and how many there were as they were shuffled.
  std::vector<size_t> left;
  size_t count = 0;
  uint64_t seenIn = 0;
  uint64_t seenReset = 0;

  void startOver() {
    last.reset();
    left.clear();
    count = 0;
  }

  // By how much each weighs; all the same without weights. Nothing when none
  // weighs anything.
  std::optional<size_t> weighed(const std::vector<double> &weights) {
    const double all = std::accumulate(weights.begin(), weights.end(), 0.0);
    if (!(all > 0.0) || !std::isfinite(all))
      return std::nullopt;
    double at = dice.roll() * all;
    std::optional<size_t> chosen;
    for (size_t i = 0; i < weights.size(); ++i) {
      if (weights[i] <= 0.0)
        continue;
      chosen = i;
      if ((at -= weights[i]) < 0.0)
        break;
    }
    return chosen;
  }

  std::optional<size_t> next(std::vector<double> weights) {
    if (order != PhPickOrder::Shuffled) {
      if (order == PhPickOrder::NotTwice && last && *last < weights.size()) {
        const double weight = std::exchange(weights[*last], 0.0);
        // The only one there is comes again.
        if (std::ranges::none_of(weights, [](double w) { return w > 0.0; }))
          weights[*last] = weight;
      }
      return weighed(weights);
    }
    if (left.empty() || count != weights.size()) {
      count = weights.size();
      left.clear();
      for (size_t i = 0; i < count; ++i)
        if (weights[i] > 0.0)
          left.push_back(i);
      for (size_t i = left.size(); i > 1; --i)
        std::swap(left[i - 1], left[dice.below(i)]);
      // The last of one round is not the first of the next.
      if (left.size() > 1 && last == left.back())
        std::swap(left.back(), left[dice.below(left.size() - 1)]);
    }
    if (left.empty())
      return std::nullopt;
    const size_t chosen = left.back();
    left.pop_back();
    return chosen;
  }
};

PhPickNode::PhPickNode() : _impl(std::make_unique<Impl>()) {
  setName("Pick");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addExecInput("reset");
  addInput("list", "any");
  addInput("weights", "any");
  addOutput("item", "any");
  addOutput("index", "number");
  addExecOutput("out");
  addExecOutput("end");
}

PhPickNode::~PhPickNode() = default;

PhPickOrder PhPickNode::order() const { return _impl->order; }
void PhPickNode::setOrder(PhPickOrder order) {
  if (_impl->order == order)
    return;
  _impl->order = order;
  _impl->left.clear();
  notifyPropertyChanged("order");
}

int PhPickNode::seed() const { return _impl->seed; }
void PhPickNode::setSeed(int seed) {
  if (_impl->seed == seed)
    return;
  _impl->seed = seed;
  _impl->dice = Dice(seed);
  notifyPropertyChanged("seed");
}

void PhPickNode::process() {
  const uint64_t reset = findInput("reset")->revision();
  const uint64_t in = findInput("in")->revision();
  if (std::exchange(_impl->seenReset, reset) != reset)
    _impl->startOver();
  if (std::exchange(_impl->seenIn, in) == in)
    return;

  const PhValueList list = phItemsOf(findInput("list")->value());
  const PhValueList given = phItemsOf(findInput("weights")->value());
  std::vector<double> weights(list.size(), 1.0);
  // One without a weight of its own has none once there are any.
  if (!given.empty())
    for (size_t i = 0; i < weights.size(); ++i) {
      const double weight = i < given.size() ? given[i].toReal() : 0.0;
      weights[i] = std::isfinite(weight) ? std::max(0.0, weight) : 0.0;
    }
  const auto chosen = _impl->next(std::move(weights));
  if (!chosen)
    return;
  _impl->last = chosen;
  findOutput("item")->setValue(list[*chosen]);
  findOutput("index")->setValue(static_cast<int64_t>(*chosen));
  trigger("out");
  if (_impl->order == PhPickOrder::Shuffled && _impl->left.empty())
    trigger("end");
}

void PhPickNode::onStart() {
  PhGraphNode::onStart();
  _impl->dice = Dice(_impl->seed);
  _impl->startOver();
  _impl->seenIn = findInput("in")->revision();
  _impl->seenReset = findInput("reset")->revision();
}

PH_REGISTRATION {
  PhType<PhRandomWalkNode>("RandomWalkNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Label, "Random Walk")
      .typeMeta(PhMeta::Description,
                "A number that wanders between min and max: each pulse takes "
                "it up to a step up or down from where it was. It begins in "
                "the middle.")
      .property("whole", &PhRandomWalkNode::whole, &PhRandomWalkNode::setWhole)
      .meta(PhMeta::Description, "Whole numbers only.")
      .property("seed", &PhRandomWalkNode::seed, &PhRandomWalkNode::setSeed)
      .meta(PhMeta::Description,
            "The same number gives the same walk at every start. 0 gives "
            "another one each time.");

  PhEnum<PhPickOrder>("PickOrder")
      .module("Graph")
      .value("Any", PhPickOrder::Any)
      .value("NotTwice", PhPickOrder::NotTwice)
      .value("Shuffled", PhPickOrder::Shuffled);
  PhType<PhPickNode>("PickNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description,
                "An item of a list, by chance, with each pulse. weights, one "
                "for each item, makes some more likely than others; one of 0 "
                "never comes.")
      .property("order", &PhPickNode::order, &PhPickNode::setOrder)
      .meta(PhMeta::Description,
            "Any may give one again and again. NotTwice never gives the last "
            "one again. Shuffled gives each once before any comes again, and "
            "end fires with the last of them.")
      .property("seed", &PhPickNode::seed, &PhPickNode::setSeed)
      .meta(PhMeta::Description,
            "The same number gives the same order at every start. 0 gives "
            "another one each time.");
}
