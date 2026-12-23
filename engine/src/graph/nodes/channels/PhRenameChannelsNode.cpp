#include "graph/nodes/channels/PhRenameChannelsNode.hpp"

#include "graph/PhChannels.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <format>
#include <utility>
#include <vector>

struct PhRenameChannelsNode::Impl {
  explicit Impl(PhRenameChannelsNode *node) : status(node) {}

  std::string from = "*";
  std::string to = "*";
  PhStatus status;

  // The names that came in and what they became: worked out once for as long as
  // they are the same.
  std::shared_ptr<const PhChannels::Names> names;
  std::shared_ptr<const PhChannels::Names> renamed;

  static std::string filled(const std::string &word,
                            const std::vector<std::string> &stoodFor) {
    std::string name;
    size_t next = 0;
    for (const char c : word)
      if (c != '*')
        name += c;
      else if (next < stoodFor.size())
        name += stoodFor[next++];
    return name;
  }

  void rename(std::shared_ptr<const PhChannels::Names> given) {
    names = std::move(given);
    const auto wanted = PhChannelPattern::read(from);
    const auto becomes = PhChannelPattern::read(to);
    std::vector<bool> used(wanted.size(), false);
    auto own = std::make_shared<PhChannels::Names>(*names);
    for (std::string &name : *own)
      for (size_t i = 0; i < wanted.size() && !becomes.empty(); ++i)
        if (const auto stoodFor = wanted[i].match(name)) {
          used[i] = true;
          const auto &word = becomes[std::min(i, becomes.size() - 1)].word();
          if (std::string other = filled(word, *stoodFor); !other.empty())
            name = std::move(other);
          break;
        }
    PhChannels::makeUnique(*own);
    renamed = std::move(own);
    const auto unused = std::ranges::find(used, false);
    if (unused == used.end() || becomes.empty())
      status.ok("Ready");
    else
      status.warning(std::format(
          "No channel is named {}",
          wanted[static_cast<size_t>(unused - used.begin())].word()));
  }
};

PhRenameChannelsNode::PhRenameChannelsNode()
    : _impl(std::make_unique<Impl>(this)) {
  setName("Rename Channels");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  _impl->status.ok("Ready");
  addInput("in", "channels");
  addOutput("out", "channels");
}

PhRenameChannelsNode::~PhRenameChannelsNode() = default;

const std::string &PhRenameChannelsNode::from() const { return _impl->from; }
void PhRenameChannelsNode::setFrom(const std::string &from) {
  if (_impl->from == from)
    return;
  _impl->from = from;
  _impl->names.reset();
  notifyPropertyChanged("from");
}
const std::string &PhRenameChannelsNode::to() const { return _impl->to; }
void PhRenameChannelsNode::setTo(const std::string &to) {
  if (_impl->to == to)
    return;
  _impl->to = to;
  _impl->names.reset();
  notifyPropertyChanged("to");
}

PhDiagnostic PhRenameChannelsNode::status() const {
  return _impl->status.get();
}

void PhRenameChannelsNode::process() {
  const PhVariant &value = findInput("in")->value();
  const auto channels = PhChannels::from(value);
  if (!channels) {
    if (value.isValid() && !value.isNull())
      _impl->status.error("What comes in is not numbers");
    findOutput("out")->setValue(PhVariant());
    _impl->names.reset();
    return;
  }
  if (!_impl->names || (_impl->names != channels->names() &&
                        *_impl->names != *channels->names()))
    _impl->rename(channels->names());
  findOutput("out")->setValue(PhVariant(
      std::make_shared<PhChannels>(_impl->renamed, channels->values())));
}

PH_REGISTRATION {
  PhType<PhRenameChannelsNode>("RenameChannelsNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Channels")
      .typeMeta(PhMeta::Label, "Rename Channels")
      .typeMeta(PhMeta::Description, "Gives channels other names.")
      .property("from", &PhRenameChannelsNode::from,
                &PhRenameChannelsNode::setFrom)
      .meta(PhMeta::Description,
            "The names to change, apart by spaces or commas. * is any text, ? "
            "any one character and [1-8] a number from 1 to 8. What has no "
            "names is ch1, ch2 and so on.")
      .property("to", &PhRenameChannelsNode::to, &PhRenameChannelsNode::setTo)
      .meta(PhMeta::Description,
            "What each becomes, in the same order; the last is for all that "
            "are left. * is what the *, ? or [ ] stood for: ch[1-8] to fader* "
            "makes ch3 fader3.")
      .readOnlyProperty("status", &PhRenameChannelsNode::status)
      .meta(PhMeta::Description, "Whether there is a channel for each name.");
}
