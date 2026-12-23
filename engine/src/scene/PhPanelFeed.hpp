#pragma once

#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhPointerRouting.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// The controls of one canvas as they look now, for whoever draws them somewhere
// else (PhCanvasPageNode, in a browser).
struct PH_API PhPanelPicture {
  struct Control {
    std::string layerId;
    // A layer's pixel, from its top-left, to the canvas's.
    PhPointerAffine place;
    PhVector2f size{0.0f, 0.0f};
    float opacity = 1.0f;
    bool takesPointer = false;
    bool takesText = false;
    bool isOpen = false; // over the rest, and pressed anywhere
    std::string text;
    // The parts of it that a text is typed into, when it is not all of it, in
    // its pixels from the top-left.
    struct Place {
      std::string name;
      PhRectf rect;
      std::string text;
      bool operator==(const Place &other) const = default;
    };
    std::vector<Place> places;
    // PhPanelPainter::json, and a number that is another when that is.
    std::shared_ptr<const std::string> look;
    uint64_t lookRevision = 0;

    // Whether it is all as `other` has it.
    bool isAs(const Control &other) const;
  };
  std::string sceneId;
  PhVector2f size{0.0f, 0.0f};   // of the canvas
  std::vector<Control> controls; // back to front

  const Control *find(const std::string &layerId) const;
};

/**
 * @brief The canvases somebody watches the controls of
 *
 * A composite publishes the picture of a canvas after each step for as long as
 * it is watched, from its own thread; it is read from any.
 */
class PH_API PhPanelFeed {
public:
  // Watched until the last one lets go of what it is given.
  static std::shared_ptr<const void> watch(const std::string &canvasId);
  static bool isWatched(const std::string &canvasId);
  static void publish(const std::string &canvasId,
                      std::shared_ptr<const PhPanelPicture> picture);
  // Null until there is one.
  static std::shared_ptr<const PhPanelPicture>
  latest(const std::string &canvasId);
};
