#pragma once

#include "reflection/PhApi.hpp"
#include "scene/PhSceneProgram.hpp"

#include <optional>
#include <string>
#include <vector>

/**
 * @brief Which picture each Scene Input is given just now
 *
 * The wires of a Scene Flow, as far as they hold: what an input is wired to
 * depends on the state its scene is in (PhSceneDirector). The director says it
 * on the engine's thread; the inputs read it on their scenes', once a step, and
 * say which picture they have in hand, so that a state is not on before what
 * its scenes draw with is there.
 *
 * ⚠️ As PhSceneProgram: the director is not asked, and nothing is called under
 * the lock.
 */
class PH_API PhSceneWiring {
public:
  // A Scene Input, by its component's id, and its picture.
  struct Wire {
    std::string sceneId;
    std::string inputId;
    PhScenePicture picture;

    bool operator==(const Wire &) const = default;
  };

  // All there are: in the place of those before.
  static void publish(std::vector<Wire> wires);

  // By an input, each step: what it is to show, nothing for one that is not
  // wired. `inHand` is what it can show by now.
  static std::optional<PhScenePicture> look(const std::string &sceneId,
                                            const std::string &inputId,
                                            const PhScenePicture &inHand);
  // By an input that goes.
  static void leave(const std::string &sceneId, const std::string &inputId);

  // Whether the inputs of a scene that looked within a second have what they
  // are wired to.
  static bool isInHand(const std::string &sceneId);
};