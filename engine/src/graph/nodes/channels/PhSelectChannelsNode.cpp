#include "graph/nodes/channels/PhSelectChannelsNode.hpp"

#include "graph/PhChannels.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <format>
#include <utility>
#include <vector>

struct PhSelectChannelsNode::Impl {
  explicit Impl(PhSelectChannelsNode *node) : status(node) {}

  std::string text = "*";
  std::vector<PhChannelPattern> words = PhChannelPattern::read(text);
  PhStatus status;

  // Where the chosen ones are among `names`: looked for once for as long as the
  // names are the same.
  std::shared_ptr<const PhChannels::Names> names;
  std::vector<size_t> places;
  std::shared_ptr<const PhChannels::Names> chosen;

  void choose(std::shared_ptr<const PhChannels::Names> from) {
    names = std::move(from);
    places.clear();
    std::string missing;
    std::vector<bool> taken(names->size(), false);
    if (!words.empty() && words.front().excludes())
      for (size_t i = 0; i < names->size(); ++i) {
        places.push_back(i);
        taken[i] = true;
      }
    for (const PhChannelPattern &word : words) {
      if (word.excludes()) {
        std::erase_if(places, [&](size_t i) {
          if (!word.match((*names)[i]))
            return false;
          taken[i] = false;
          return true;
        });
        continue;
      }
      bool found = false;
      for (size_t i = 0; i < names->size(); ++i) {
        if (!word.match((*names)[i]))
          continue;
        found = true;
        if (!taken[i])
          places.push_back(i);
        taken[i] = true;
      }
      if (!found && missing.empty())
        missing = word.word();
    }
    auto own = std::make_shared<PhChannels::Names>();
    for (const size_t i : places)
      own->push_back((*names)[i]);
    chosen = std::move(own);
    if (missing.empty())
      status.ok("Ready");
    else
      status.warning(std::format("No channel is named {}", missing));
  }
};

PhSelectChannelsNode::PhSelectChannelsNode()
    : _impl(std::make_unique<Impl>(this)) {
  setName("Select Channels");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  _impl->status.ok("Ready");
  addInput("in", "channels");
  addOutput("out", "channels");
}

PhSelectChannelsNode::~PhSelectChannelsNode() = default;

const std::string &PhSelectChannelsNode::channels() const {
  return _impl->text;
}
void PhSelectChannelsNode::setChannels(const std::string &channels) {
  if (_impl->text == channels)
    return;
  _impl->text = channels;
  _impl->words = PhChannelPattern::read(channels);
  _impl->names.reset();
  notifyPropertyChanged("channels");
}

PhDiagnostic PhSelectChannelsNode::status() const {
  return _impl->status.get();
}

void PhSelectChannelsNode::process() {
  const PhVariant &value = findInput("in")->value();
  const auto from = PhChannels::from(value);
  if (!from) {
    if (value.isValid() && !value.isNull())
      _impl->status.error("What comes in is not numbers");
    findOutput("out")->setValue(PhVariant());
    _impl->names.reset();
    return;
  }
  if (!_impl->names ||
      (_impl->names != from->names() && *_impl->names != *from->names()))
    _impl->choose(from->names());
  std::vector<double> values;
  values.reserve(_impl->places.size());
  for (const size_t i : _impl->places)
    values.push_back(from->values()[i]);
  findOutput("out")->setValue(PhVariant(
      std::make_shared<PhChannels>(_impl->chosen, std::move(values))));
}

PH_REGISTRATION {
  PhType<PhSelectChannelsNode>("SelectChannelsNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Channels")
      .typeMeta(PhMeta::Label, "Select Channels")
      .typeMeta(PhMeta::Description,
                "Some of the channels, by their names, in the order they are "
                "asked for. One of them goes on to a number input.")
      .property("channels", &PhSelectChannelsNode::channels,
                &PhSelectChannelsNode::setChannels)
      .meta(PhMeta::Description,
            "Names, apart by spaces or commas. * is any text, ? any one "
            "character, [1-8] a number from 1 to 8, and !name leaves one out: "
            "fader* !fader3. What has no names is ch1, ch2 and so on.")
      .readOnlyProperty("status", &PhSelectChannelsNode::status)
      .meta(PhMeta::Description, "Whether there is a channel for each name.");
}
