#pragma once

#include "command/property/PhPropertyEditSession.hpp"
#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <optional>
#include <string>

class PhSceneComposite;
class PhTextLayerComponent;

// A person writes what a Text layer says: every letter is seen as it comes, and
// all of it is one step to undo. That of a layer that has just been made is a
// part of the making, and one that is left without any text goes again. It
// grows from its upper left corner on, and a text that was there from where
// that begins (PhTextAnchor).
//
// All of it where the scene runs.
class PH_API PhTextWriting {
public:
  // Whether there is such a text, that may be changed. `isNew`: the last step
  // made it.
  bool begin(PhSceneComposite &scene, std::string layerId, bool isNew);
  // False once the layer is gone.
  bool write(PhSceneComposite &scene, const std::string &text);
  void finish(PhSceneComposite &scene);

  bool isWriting() const { return !_layerId.empty(); }
  const std::string &layerId() const { return _layerId; }
  // What it said at first.
  const std::string &before() const { return _before; }
  // Where the layer is, in the world.
  std::optional<PhRectf> bounds(PhSceneComposite &scene) const;

private:
  PhTextLayerComponent *text(PhSceneComposite &scene) const;

  std::string _layerId;
  std::string _before;
  bool _isNew = false;
  PhPropertyEditSession _edit; // of one that was there
  size_t _step = 0; // where the history was after the one that made it
};
