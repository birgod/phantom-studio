#include "timeline/PhMotionSteps.hpp"

#include <animation/PhTimeline.hpp>
#include <command/PhCommandGroup.hpp>
#include <command/property/PhSetPropertyCommand.hpp>
#include <core/PhNode.hpp>

#include <ranges>
#include <utility>

namespace PhMotionSteps {

namespace {

// Has its keys already: Auto Key is to see no edits in it.
class PhPutMotion final : public PhCommandGroup {
public:
  using PhCommandGroup::PhCommandGroup;
  void forEachEdit(const EditVisitor &) const override {}
};

} // namespace

std::unique_ptr<PhCommand> stepOf(const std::string &name,
                                  std::vector<std::unique_ptr<PhCommand>> added,
                                  std::vector<PhScenePropertyEdit> edits) {
  std::erase_if(edits, [](const PhScenePropertyEdit &edit) {
    const auto *node = dynamic_cast<PhNode *>(edit.target.get());
    return node && node->isPropertyLocked(edit.name);
  });
  // Each knows what it changes from while all is as it is now.
  std::vector<std::unique_ptr<PhCommand>> sets;
  for (PhScenePropertyEdit &edit : edits)
    sets.push_back(std::make_unique<PhSetPropertyCommand>(
        edit.target.get(), std::move(edit.name), std::move(edit.value)));
  for (const auto &add : std::views::reverse(added))
    add->undo();
  if (sets.empty())
    return nullptr;
  auto made = std::make_unique<PhPutMotion>(name);
  for (auto &add : added)
    made->add(std::move(add));
  for (auto &set : sets)
    made->add(std::move(set));
  return made;
}

std::optional<PhVariant> valueAt(const PhTimeline &timeline, int track,
                                 const std::string &path, double time) {
  const auto index = static_cast<size_t>(track);
  for (auto &sample : timeline.sampleTrack(index, time))
    if (sample.path == path)
      return std::move(sample.value);
  for (auto &ended : timeline.sampleEnded(index, -1.0, time))
    if (ended.path == path)
      return std::move(ended.value);
  return std::nullopt;
}

} // namespace PhMotionSteps
