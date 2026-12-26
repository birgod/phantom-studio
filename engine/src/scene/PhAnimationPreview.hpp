#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>

class PhAnimationBinding;
class PhAnimationHost;
class PhCommand;
class PhObject;

/**
 * @brief A clip or a timeline looked at in a scene that stands still
 *
 * Shows what an Animation or a Timeline has at a time without its becoming the
 * scene: under each value it puts in place the object keeps its own
 * (PhPreviewValues), which is what is saved and what is back when the preview
 * ends. The scene ends it before it starts.
 *
 * An edit of something that is moved is then one of the object's own value
 * (PhSetPropertyCommand), and gone from sight when it is shown again. Whoever
 * makes a key of it has the object keep its own (keepOwnCommand).
 *
 * One for each scene, touched on its thread.
 */
class PH_API PhAnimationPreview {
public:
  PhAnimationPreview() = default;
  ~PhAnimationPreview();
  PhAnimationPreview(const PhAnimationPreview &) = delete;
  PhAnimationPreview &operator=(const PhAnimationPreview &) = delete;

  // In place of whatever was shown: another time, another clip of the host,
  // another host.
  void show(PhAnimationHost &host, double time);
  // The same, of what `place` puts in place.
  void show(PhObject &shown, const std::function<void()> &place);
  // Nothing goes back from one put() to the next, as when it plays. Joins what
  // is being shown already.
  void begin(PhObject &shown);
  // ⚠️ Does nothing once it has ended: a timeline that is told to pause still
  // sets what it animates once more, which would be the scene's.
  void put(const PhAnimationBinding &binding, const PhVariant &value);
  void end();
  bool isShowing() const { return _isShowing; }
  // The component; null once it is gone from the scene.
  PhObject *shown() const { return _shown.get(); }

  // The one showing in the scene `object` is in, if any.
  static PhAnimationPreview *over(const PhObject &object);
  // Holds what is about to be moved too, until it is next shown.
  void hold(PhObject &object, const std::string &property);
  // Goes with the key that was made of an edit, in the same step to undo and
  // after the edit: `property` of `object` is `own` again under what is shown,
  // or altogether where nothing is.
  static std::unique_ptr<PhCommand>
  keepOwnCommand(PhObject &object, std::string property, PhVariant own);

private:
  // Objects by what their properties are held under. An address is another's
  // once the reference to it is empty.
  using Held =
      std::map<std::pair<const PhObject *, std::string>, PhRef<PhObject>>;
  static void letGo(const Held &held);

  PhRef<PhObject> _shown;
  bool _isShowing = false;
  Held _held;
};
