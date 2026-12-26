#include "scene/PhAnimationPreview.hpp"

#include "animation/PhAnimationBinding.hpp"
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

void PhAnimationPreview::show(PhAnimationHost &host, double time) {
  show(dynamic_cast<PhObject &>(host), [&] {
    host.sample(std::max(time, 0.0),
                [this](const PhAnimationBinding &binding,
                       const PhVariant &value) { put(binding, value); });
  });
}

void PhAnimationPreview::show(PhObject &shown,
                              const std::function<void()> &place) {
  if (_isShowing && this->shown() != &shown)
    end();
  begin(shown);
  Held before = std::exchange(_held, {});
  place();
  // What this one does not move goes back.
  std::erase_if(before,
                [&](const auto &each) { return _held.contains(each.first); });
  letGo(before);
}

void PhAnimationPreview::begin(PhObject &shown) {
  if (!std::exchange(_isShowing, true))
    ++g_showing;
  else if (this->shown())
    return;
  _shown = PhRef<PhObject>(&shown);
}

void PhAnimationPreview::put(const PhAnimationBinding &binding,
                             const PhVariant &value) {
  PhObject *object = binding.object();
  if (!_isShowing || !object)
    return;
  hold(*object, std::string(binding.property()));
  binding.apply(value);
}

void PhAnimationPreview::end() {
  if (!std::exchange(_isShowing, false))
    return;
  --g_showing;
  _shown.reset();
  letGo(std::exchange(_held, {}));
}

void PhAnimationPreview::letGo(const Held &held) {
  for (const auto &[key, object] : held)
    if (PhObject *left = object.get())
      PhPreviewValues::letGo(*left, key.second);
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
    _held.insert_or_assign({&object, std::move(name)},
                           PhRef<PhObject>(&object));
}

std::unique_ptr<PhCommand>
PhAnimationPreview::keepOwnCommand(PhObject &object, std::string property,
                                   PhVariant own) {
  return std::make_unique<PhKeepOwnValueCommand>(object, std::move(property),
                                                 std::move(own));
}
