#include "timeline/PhPartMotions.hpp"

#include "timeline/PhKeyables.hpp"
#include "timeline/PhTimelineOwner.hpp"
#include <animation/PhTimeline.hpp>
#include <core/PhLog.hpp>
#include <math/PhExpression.hpp>
#include <math/PhTween.hpp>
#include <scene/PhComponent.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneNode.hpp>
#include <scene/prefab/PhPrefabUse.hpp>

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace PhPartMotions {

namespace {

using PhMotionPresets::Kind;
using Members = std::map<std::string, PhVariant>;

const std::string kPath = std::string("values[") + kShown + "]";

// What comes one after the other in it has its own easing.
constexpr Motion kMotions[] = {{"templateIn", "Template In", Kind::In, 1.2},
                               {"templateOut", "Template Out", Kind::Out, 0.8}};

std::optional<double> numberOf(const PhVariant &value) {
  const auto number = PhExpressionValue::from(value);
  return number && number->width == 1 ? std::optional(number->v[0])
                                      : std::nullopt;
}

bool hasControl(const PhPrefabUse &use, std::string_view name) {
  const auto names = use.controlNames();
  return std::ranges::find(names, name) != names.end();
}

// All that is given of the prefab, with `shown` as it is to be.
PhVariant valuesWith(const PhPrefabUse &use, double shown) {
  Members values;
  if (const auto now = use.values().getAs<Members>())
    values = *now;
  values[kShown] = PhVariant(shown);
  return PhVariant(std::make_shared<Members>(std::move(values)));
}

} // namespace

std::span<const Motion> all() { return kMotions; }

const Motion *find(std::string_view id) {
  const auto it = std::ranges::find_if(
      kMotions, [&](const Motion &motion) { return motion.id == id; });
  return it == std::end(kMotions) ? nullptr : &*it;
}

PhComponent *partOf(PhObject &object) {
  const auto *component = dynamic_cast<PhComponent *>(&object);
  auto *node =
      component ? component->ownerNode() : dynamic_cast<PhSceneNode *>(&object);
  if (!node)
    return nullptr;
  for (PhComponent *each : node->nodeComponents())
    if (const PhPrefabUse *use = each ? PhPrefabUse::of(*each) : nullptr;
        use && !use->isEditing() && hasControl(*use, kShown))
      if (const auto keyable = PhKeyables::keyableAt(*each, kPath);
          keyable && numberOf(keyable->second))
        return each;
  return nullptr;
}

Placed placed(PhScene &scene, PhObject *owner,
              const std::vector<std::string> &objectIds, const Motion &motion,
              double time, const std::string &name) {
  Placed result;
  if (!owner)
    return result;
  PhMotionSteps::Making making;
  const bool comes = motion.kind == Kind::In;
  auto edits = PhTimelineOwner::edited(
      scene, owner, [&](PhScene &, PhTimeline &timeline) {
        std::vector<PhComponent *> done;
        for (const std::string &id : objectIds) {
          PhObject *object = scene.findObjectById(id);
          PhComponent *part = object ? partOf(*object) : nullptr;
          if (!part || part->isLockedInHierarchy() ||
              std::ranges::find(done, part) != done.end())
            continue;
          done.push_back(part);
          const auto keyable = PhKeyables::keyableAt(*part, kPath);
          const double own = numberOf(keyable->second).value_or(1.0);
          // On from where another one has it, or from all of it.
          double from = comes ? 0.0 : 1.0;
          if (!comes && PhMotionSteps::isKeyed(timeline, owner, *part, kPath))
            if (const auto now = numberOf(PhMotionSteps::valueOf(
                    timeline, owner, *part, kPath, std::max(time, 0.0)));
                now && *now > 0.0)
              from = *now;
          PhKeyEdits::Keys keys;
          if (!PhMotionSteps::put(timeline, owner, *part,
                                  {.path = kPath,
                                   .typeName = keyable->first,
                                   .from = {from},
                                   .to = {comes ? 1.0 : 0.0},
                                   .seconds = motion.seconds,
                                   .easing = PhTweenEasing::Linear},
                                  std::max(time, 0.0), keys)) {
            PH_LOG_WARN("{}: the animation clip does not reach its {}",
                        part->ownerNode()->name(),
                        PhTimelineOwner::componentName(*part).toStdString());
            continue;
          }
          if (PhTimelineOwner::isTimeline(owner)) {
            std::vector<const char *> names;
            for (const Motion &each : kMotions)
              names.push_back(each.name);
            PhMotionSteps::nameTrack(timeline, keys.front().track, *part,
                                     motion.name, names);
          }
          result.keys.insert(result.keys.end(), keys.begin(), keys.end());
          // Where that is only shown over what the scene is, that is to be all
          // of it.
          const double rest = PhTimelineOwner::canPreview(owner)
                                  ? (own > 0.0 ? own : 1.0)
                                  : from;
          if (rest != own)
            making.settings.push_back(
                {PhRef<PhObject>(part), "values",
                 valuesWith(*PhPrefabUse::of(*part), rest)});
        }
        return !result.keys.empty();
      });
  result.step = making.step(name, std::move(edits));
  if (!result.step)
    result.keys.clear();
  return result;
}

} // namespace PhPartMotions
