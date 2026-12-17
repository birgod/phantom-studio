#include "graph/run/PhGraphRunRecord.hpp"

#include "core/PhImage.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhRequestGraphNode.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <utility>

namespace {

using Clock = PhGraphRunRecord::Clock;
using Values = std::map<std::string, PhVariant>;

constexpr size_t kItemsKept = 50; // and as many that failed
// A machine that runs a robot moves for as long as it is on.
constexpr size_t kTransitionsKept = 200;
constexpr size_t kLongestText = 16 * 1024;
constexpr size_t kLargestValue = 64 * 1024;

std::string cut(const std::string &text, size_t most) {
  if (text.size() <= most)
    return text;
  size_t end = most;
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
    --end; // within a character
  return std::format("{}… ({} bytes)", text.substr(0, end), text.size());
}

// Whether its text is longer than what is left of `most`, looking no further
// than it has to.
bool isLarger(const PhVariant &value, size_t &most) {
  const auto take = [&](size_t size) {
    const bool larger = size > most;
    most -= larger ? most : size;
    return larger;
  };
  if (value.isString())
    return take(value.toString().size());
  if (const auto list = value.getAs<std::vector<PhVariant>>()) {
    for (const auto &element : *list)
      if (isLarger(element, most))
        return true;
    return take(2);
  }
  if (const auto object = value.getAs<Values>()) {
    for (const auto &[key, member] : *object)
      if (take(key.size() + 4) || isLarger(member, most))
        return true;
    return take(2);
  }
  return take(8);
}

// The value as a record keeps it: what it says, not what it holds (a picture).
PhVariant recorded(const PhVariant &value) {
  if (value.isString()) {
    const std::string text = value.toString();
    return text.size() > kLongestText ? PhVariant(cut(text, kLongestText))
                                      : value;
  }
  if (phIsStructured(value)) {
    size_t most = kLargestValue;
    return isLarger(value, most)
               ? PhVariant(cut(phValueJson(value), kLongestText))
               : value;
  }
  if (!value.isValid() || value.isNull() || value.isBool() || value.isNumeric())
    return value;
  if (const auto image = value.getAs<PhImage>())
    return PhVariant(
        std::format("image {}x{}", image->width(), image->height()));
  const std::string text = phValueText(value);
  return PhVariant(cut(text.empty() ? value.toString() : text, kLongestText));
}

PhVariant valuesOf(const std::vector<PhGraphPort *> &ports) {
  auto values = std::make_shared<Values>();
  for (const auto *port : ports)
    if (port->isData() && port->value().isValid())
      (*values)[port->getName()] = recorded(port->value());
  return PhVariant(std::move(values));
}

double seconds(Clock::duration duration) {
  return std::chrono::duration<double>(duration).count();
}

} // namespace

struct PhGraphRunRecord::Impl {
  struct Entry {
    PhGraphRunStep step;
    Clock::time_point began;
    std::optional<Clock::time_point> busySince;
    uint64_t revisions = 0; // of its ports, as they were last written down
    std::map<std::string, uint64_t> pulses;
  };

  mutable std::mutex mutex;
  std::unordered_map<std::string, std::string> files;
  std::map<std::string, size_t> byNode; // by its id in the instance
  std::vector<Entry> entries;           // in the order they first ran
  std::vector<PhGraphRunStep> inItems;
  size_t itemsKept = 0;
  size_t failedKept = 0;
  Clock::time_point start = Clock::now();

  Entry *entryFor(const PhGraphNode &node, Clock::time_point began) {
    const auto [known, isNew] = byNode.emplace(node.getId(), entries.size());
    if (!isNew)
      return &entries[known->second];
    const auto file = files.find(node.getId());
    if (file == files.end()) {
      byNode.erase(known);
      return nullptr;
    }
    Entry &entry = entries.emplace_back();
    entry.step.nodeId = file->second;
    entry.step.nodeName = node.getName();
    entry.began = began;
    return &entry;
  }
};

PhGraphRunRecord::PhGraphRunRecord() : _impl(std::make_unique<Impl>()) {}
PhGraphRunRecord::~PhGraphRunRecord() = default;

void PhGraphRunRecord::know(
    std::unordered_map<std::string, std::string> files) {
  std::lock_guard lock(_impl->mutex);
  _impl->files = std::move(files);
}

void PhGraphRunRecord::begin() {
  std::lock_guard lock(_impl->mutex);
  _impl->start = Clock::now();
  for (auto &entry : _impl->entries) {
    entry.step.runs = 0;
    entry.step.duration = 0.0;
    entry.began = _impl->start;
  }
}

void PhGraphRunRecord::ran(const PhGraphNode &node, Clock::time_point began,
                           Clock::time_point ended) {
  std::lock_guard lock(_impl->mutex);
  Impl::Entry *entry = _impl->entryFor(node, began);
  if (!entry)
    return;
  PhGraphRunStep &step = entry->step;
  uint64_t revisions = 1;
  for (const auto *port : node.getAllPorts())
    revisions += port->revision();
  // A node run every frame (a trigger listening) that did nothing new is not
  // a run of it.
  if (revisions == entry->revisions && !entry->busySince &&
      !node.needsGraphTick())
    return;
  if (step.runs == 0)
    entry->began = began;
  // One at work (a request) is run every step until it is done.
  if (!entry->busySince)
    ++step.runs;
  const Clock::time_point since = entry->busySince.value_or(began);
  if (node.needsGraphTick()) {
    entry->busySince = since;
    step.state = PhGraphRunState::Running;
  } else {
    entry->busySince.reset();
    step.duration += seconds(ended - since);
    step.state = PhGraphRunState::Succeeded;
    step.error.clear();
  }

  if (std::exchange(entry->revisions, revisions) == revisions)
    return;
  for (const auto *output : node.getOutputs()) {
    if (!output->isExec())
      continue;
    uint64_t &seen = entry->pulses[output->getName()];
    if (std::exchange(seen, output->revision()) == output->revision())
      continue;
    if (std::ranges::find(step.fired, output->getName()) == step.fired.end())
      step.fired.push_back(output->getName());
    if (output->getName() == "failed") {
      step.state = PhGraphRunState::Failed;
      step.error = node.failureMessage();
    }
  }
  if (const auto *request = dynamic_cast<const PhRequestGraphNode *>(&node))
    step.attempts = request->attempts();
  step.inputs = valuesOf(node.getInputs());
  step.outputs = valuesOf(node.getOutputs());
}

void PhGraphRunRecord::kept(const PhGraphNode &node) {
  std::lock_guard lock(_impl->mutex);
  if (Impl::Entry *entry = _impl->entryFor(node, _impl->start)) {
    entry->step.state = PhGraphRunState::Succeeded;
    entry->step.inputs = valuesOf(node.getInputs());
    entry->step.outputs = valuesOf(node.getOutputs());
  }
}

void PhGraphRunRecord::moved(const PhGraphNode &machine, std::string from,
                             std::string to, std::string via) {
  std::lock_guard lock(_impl->mutex);
  const auto now = Clock::now();
  Impl::Entry *entry = _impl->entryFor(machine, now);
  if (!entry)
    return;
  auto &transitions = entry->step.transitions;
  if (transitions.size() >= kTransitionsKept)
    transitions.erase(transitions.begin());
  transitions.push_back({seconds(now - _impl->start), std::move(from),
                         std::move(to), std::move(via)});
}

void PhGraphRunRecord::failed(const PhGraphNode &node,
                              const std::string &error) {
  std::lock_guard lock(_impl->mutex);
  if (Impl::Entry *entry = _impl->entryFor(node, Clock::now())) {
    entry->step.state = PhGraphRunState::Failed;
    entry->step.error = error;
  }
}

void PhGraphRunRecord::absorb(size_t item, const PhGraphRunRecord &of,
                              bool hasFailed) {
  std::vector<PhGraphRunStep> steps;
  Clock::time_point start;
  {
    std::lock_guard lock(of._impl->mutex);
    start = of._impl->start;
  }
  std::lock_guard lock(_impl->mutex);
  size_t &kept = hasFailed ? _impl->failedKept : _impl->itemsKept;
  if (kept >= kItemsKept)
    return;
  ++kept;
  steps = of.steps();
  const double later = seconds(start - _impl->start);
  for (auto &step : steps) {
    const auto file = _impl->files.find(step.nodeId);
    if (file == _impl->files.end())
      continue;
    step.nodeId = file->second;
    step.item =
        std::to_string(item) + (step.item.empty() ? "" : "/" + step.item);
    step.startedAt += later;
    for (auto &transition : step.transitions)
      transition.at += later;
    _impl->inItems.push_back(std::move(step));
  }
}

std::vector<PhGraphRunStep> PhGraphRunRecord::steps() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<PhGraphRunStep> steps;
  steps.reserve(_impl->entries.size() + _impl->inItems.size());
  const auto now = Clock::now();
  for (const auto &entry : _impl->entries) {
    PhGraphRunStep &step = steps.emplace_back(entry.step);
    step.startedAt = seconds(entry.began - _impl->start);
    if (entry.busySince)
      step.duration += seconds(now - *entry.busySince);
  }
  std::ranges::stable_sort(steps, {}, &PhGraphRunStep::startedAt);
  steps.insert(steps.end(), _impl->inItems.begin(), _impl->inItems.end());
  return steps;
}

PH_REGISTRATION {
  PhType<PhGraphRunTransition>("GraphRunTransition")
      .module("Graph")
      .constructor<>()
      .property("at", &PhGraphRunTransition::at)
      .meta(PhMeta::Description, "Seconds since the run started.")
      .property("from", &PhGraphRunTransition::from)
      .meta(PhMeta::Description, "The state before; empty for the first.")
      .property("to", &PhGraphRunTransition::to)
      .meta(PhMeta::Description, "The state it started.")
      .property("via", &PhGraphRunTransition::via)
      .meta(PhMeta::Description,
            "The pin whose pulse led there, as \"<node>.<pin>\".");

  PhType<PhGraphRunStep>("GraphRunStep")
      .module("Graph")
      .constructor<>()
      .property("nodeId", &PhGraphRunStep::nodeId)
      .property("nodeName", &PhGraphRunStep::nodeName)
      .property("item", &PhGraphRunStep::item)
      .property("state", &PhGraphRunStep::state)
      .property("startedAt", &PhGraphRunStep::startedAt)
      .property("duration", &PhGraphRunStep::duration)
      .property("runs", &PhGraphRunStep::runs)
      .property("attempts", &PhGraphRunStep::attempts)
      .property("error", &PhGraphRunStep::error)
      .property("inputs", &PhGraphRunStep::inputs)
      .property("outputs", &PhGraphRunStep::outputs)
      .property("fired", &PhGraphRunStep::fired)
      .property("transitions", &PhGraphRunStep::transitions)
      .meta(PhMeta::Description,
            "A State Machine's moves from state to state, oldest first.");
}
