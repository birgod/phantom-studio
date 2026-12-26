#include "scene/PhAnimationPreview.hpp"

#include "animation/PhPreviewValues.hpp"
#include "command/PhCommand.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "scene/PhAnimationHost.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneNode.hpp"

#include <algorithm>
#include <atomic>
#include <utility>

namespace {

// Every edit that makes a key asks for one.
std::atomic<int> g_showing{0};

// An edit that became a key has changed the clip, not the object.
class PhKeepOwnValueCommand final : public PhCommand {
public:
  PhKeepOwnValueCommand(PhObject &object, std::string property, PhVariant own)
      : _object(&object), _property(std::move(property)), _own(std::move(own)) {
  }

  void execute() override {
    PhObject *object = _object.get();
    if (!object)
      return;
    if (auto *preview = PhAnimationPreview::over(*object)) {
      preview->hold(*object, _property);
      PhPreviewValues::setOwn(*object, _property, _own);
    } else {
      PhPropertyEditSession::applyDirect(object, _property, _own);
    }
  }
  // The edit is undone after this, and puts it back itself.
  void undo() override {}
  std::string name() const override { return "Keep " + _property; }

private:
  PhRef<PhObject> _object;
  std::string _property;
  PhVariant _own;
};

} // namespace

PhAnimationPreview::~PhAnimationPreview() {
  if (_isShowing)
    --g_showing;
}

PhAnimationHost *PhAnimationPreview::host() const {
  return dynamic_cast<PhAnimationHost *>(_host.get());
}

void PhAnimationPreview::show(PhAnimationHost &host, double time) {
  if (_isShowing && this->host() != &host)
    end();
  if (!std::exchange(_isShowing, true))
    ++g_showing;
  _host = PhRef<PhObject>(dynamic_cast<PhObject *>(&host));
  _time = std::max(time, 0.0);

  std::vector<Held> held;
  host.sample(_time,
              [&](const PhAnimationBinding &binding, const PhVariant &value) {
                PhObject &object = *binding.object();
                PhPreviewValues::hold(object, binding.property());
                for (std::string &name :
                     PhPreviewValues::namesOf(object, binding.property()))
                  held.emplace_back(PhRef<PhObject>(&object), std::move(name));
                binding.apply(value);
              });
  // What this one does not move goes back.
  std::swap(_held, held);
  for (const auto &[object, name] : held)
    if (std::ranges::none_of(_held, [&](const Held &each) {
          return each.first.get() == object.get() && each.second == name;
        }))
      if (PhObject *left = object.get())
        PhPreviewValues::letGo(*left, name);
}

void PhAnimationPreview::end() {
  if (!std::exchange(_isShowing, false))
    return;
  --g_showing;
  for (const auto &[object, name] : std::exchange(_held, {}))
    if (PhObject *left = object.get())
      PhPreviewValues::letGo(*left, name);
  _host.reset();
  _time = 0.0;
}

PhAnimationPreview *PhAnimationPreview::over(const PhObject &object) {
  if (g_showing == 0)
    return nullptr;
  const auto *component = dynamic_cast<const PhComponent *>(&object);
  const auto *node = component ? component->ownerNode()
                               : dynamic_cast<const PhSceneNode *>(&object);
  PhScene *scene = node ? node->scene() : nullptr;
  return scene && scene->animationPreview().isShowing()
             ? &scene->animationPreview()
             : nullptr;
}

void PhAnimationPreview::hold(PhObject &object, const std::string &property) {
  PhPreviewValues::hold(object, property);
  for (std::string &name : PhPreviewValues::namesOf(object, property))
    _held.emplace_back(PhRef<PhObject>(&object), std::move(name));
}

std::unique_ptr<PhCommand>
PhAnimationPreview::keepOwnCommand(PhObject &object, std::string property,
                                   PhVariant own) {
  return std::make_unique<PhKeepOwnValueCommand>(object, std::move(property),
                                                 std::move(own));
}
