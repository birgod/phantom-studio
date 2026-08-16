#pragma once

#include "PhApi.hpp"
#include "PhCanvasComponent2d.hpp"
#include <memory>
#include <string>

/**
 * @brief One target surface: a canvas that leaves the machine
 *
 * A screen is a canvas -- it has a resolution, things are placed on it, and it
 * is drawn once per step -- plus where the result goes. The two are one
 * component because half a screen has no meaning: a canvas here that went
 * nowhere would be a surface nobody sees, and a destination with no surface has
 * nothing to send.
 *
 * What is deliberately absent: which display, which card, what size. Those are
 * facts about one machine, so they live in PhOutputBindings (User scope) keyed
 * by this node's id. Committing them would send the show to the wrong screen on
 * everyone else's computer.
 */
class PH_API PhScreenComponent2d : public PhCanvasComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScreenComponent2d();
  ~PhScreenComponent2d() override;

  PhScreenComponent2d(const PhScreenComponent2d &) = delete;
  PhScreenComponent2d &operator=(const PhScreenComponent2d &) = delete;

  // Registered target type ("window", or a plugin's).
  void setTargetType(const std::string &type);
  const std::string &getTargetType() const;

  // Which instance of that target this shares. Screens naming the same target
  // composite into it -- one stream carrying two layers. Empty means one of its
  // own, named after the node.
  void setTargetName(const std::string &name);
  const std::string &getTargetName() const;

  // Which mix this screen carries, for targets that take sound. Empty means the
  // master mix -- the same thing the speakers get.
  void setAudioBus(const std::string &bus);
  const std::string &getAudioBus() const;

  // The target kinds this build can actually open, so the property offers what
  // exists rather than a fixed list a plugin may or may not back.
  std::string getTargetTypeOptions() const;
};
