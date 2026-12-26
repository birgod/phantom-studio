#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

class PhAnimationHost;
class PhCommand;
class PhObject;

/**
 * @brief A clip looked at in a scene that stands still
 *
 * Shows what an Animation has at a time without its becoming the scene: under
 * each value it puts in place the object keeps its own (PhPreviewValues), which
 * is what is saved and what is back when the preview ends. The scene ends it
 * before it starts.
 *
 * An edit of something the clip moves is then one of the object's own value
 * (PhSetPropertyCommand), and gone from sight when the clip is shown again.
 * Whoever makes a key of it has the object keep its own (keepOwnCommand).
 *
 * One for each scene, touched on its thread.
 */
class PH_API PhAnimationPreview {
public:
  PhAnimationPreview() = default;
  ~PhAnimationPreview();
  PhAnimationPreview(const PhAnimationPreview &) = delete;
  PhAnimationPreview &operator=(const PhAnimationPreview &) = delete;

  // In place of whatever it showed: another time, another clip of the host,
  // another host.
  void show(PhAnimationHost &host, double time);
  void end();
  bool isShowing() const { return _isShowing; }
  // Null once it is gone from the scene.
  PhAnimationHost *host() const;
  double time() const { return _time; }

  // The one showing in the scene `object` is in, if any.
  static PhAnimationPreview *over(const PhObject &object);
  // Holds what the clip is about to move too, until it is next shown.
  void hold(PhObject &object, const std::string &property);
  // Goes with the key that was made of an edit, in the same step to undo and
  // after the edit: `property` of `object` is `own` again under what is shown,
  // or altogether where nothing is.
  static std::unique_ptr<PhCommand>
  keepOwnCommand(PhObject &object, std::string property, PhVariant own);

private:
  // An object, and what one of its properties is held under.
  using Held = std::pair<PhRef<PhObject>, std::string>;

  PhRef<PhObject> _host;
  double _time = 0.0;
  bool _isShowing = false;
  std::vector<Held> _held;
};
