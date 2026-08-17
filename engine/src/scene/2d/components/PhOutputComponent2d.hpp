#pragma once

#include "PhCanvasComponent2d.hpp"
#include <memory>
#include <string>

/**
 * @brief A surface that leaves the machine: one device's picture
 *
 * A peer of PhCanvasComponent2d, not a property of one. The two are separate on
 * purpose: **a canvas is the resolution the content was authored at, and an
 * output is the resolution a device runs at.** Marking a canvas as an output
 * would weld those together, so changing the projector would change the surface
 * the artwork was drawn on. Keeping them apart puts a mapping in between --
 * which is where crop, fit, warp and edge blending live.
 *
 * It shares the canvas machinery (own render target at node size, children
 * composited into it) because "a surface that draws its children" is the same
 * mechanism either way. What differs is what it means and where it goes.
 *
 * Children are the layers: a PhOutputSourceComponent2d node shows a canvas from
 * this scene, and an edge-blend node multiplies a ramp over the result. So a
 * video wall, a multi-source stream and a soft-edged projector pair are all the
 * same shape -- an output with several children.
 *
 * What is deliberately absent: which display, which card, what size on screen.
 * Those are facts about one machine, so they live in PhOutputBindings (User
 * scope) keyed by this node's id. Committing them would send the show to the
 * wrong screen on everyone else's computer.
 */
class PH_API PhOutputComponent2d : public PhCanvasComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOutputComponent2d();
  ~PhOutputComponent2d() override;

  PhOutputComponent2d(const PhOutputComponent2d &) = delete;
  PhOutputComponent2d &operator=(const PhOutputComponent2d &) = delete;

  // Off means the surface still draws -- you can see it and lay it out -- but
  // nothing is sent. Rigging an output should not require lighting up a
  // projector, and during a show one node has to be silenceable on its own.
  void setOutputEnabled(bool enabled);
  bool isOutputEnabled() const;

  // Registered target type ("window", or a plugin's).
  void setTargetType(const std::string &type);
  const std::string &getTargetType() const;

  // Which instance of that target this shares. Outputs naming the same target
  // composite into it -- one stream carrying two layers. Empty means one of its
  // own, named after the node.
  void setTargetName(const std::string &name);
  const std::string &getTargetName() const;

  // Which mix this output carries, for targets that take sound. Empty means the
  // master mix -- the same thing the speakers get.
  void setAudioBus(const std::string &bus);
  const std::string &getAudioBus() const;

  // The target kinds this build can actually open, so the property offers what
  // exists rather than a fixed list a plugin may or may not back.
  std::string getTargetTypeOptions() const;
};
