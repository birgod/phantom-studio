#pragma once

#include "PhApi.hpp"
#include "PhScene2d.hpp"

/**
 * @brief The output configuration: which screens exist and what each one shows
 *
 * A venue, not a programme. One of these describes a physical arrangement --
 * these projectors, that LED wall, this stream -- and the content scenes know
 * nothing about it.
 *
 * **It is a PhScene2d.** Placing a picture on a surface, cropping it, warping
 * it and blending its edges are the things a 2D scene already does, and doing
 * them again for outputs would be a second implementation of the same editors.
 * What a separate type buys is the part that is genuinely different: only
 * output components are offered here, only these scenes produce outputs, and
 * the editor can give it a routing panel of its own.
 *
 * **Open means live.** There is no setting naming the active one: a project can
 * hold several profiles (main venue, rehearsal room, the desk) and the one you
 * open is the one that goes out. That also puts the choice on the right side of
 * the settings split -- which venue this machine is at is a fact about this
 * machine, and committing it would send the show to the wrong screen on
 * everyone else's.
 *
 * Nothing here is authored content. A screen shows what a
 * PhOutputSourceComponent2d names, so an output scene is entirely references.
 */
class PH_API PhOutputScene : public PhScene2d {
public:
  PhOutputScene();
  ~PhOutputScene() override;

  PhOutputScene(const PhOutputScene &) = delete;
  PhOutputScene &operator=(const PhOutputScene &) = delete;
};
