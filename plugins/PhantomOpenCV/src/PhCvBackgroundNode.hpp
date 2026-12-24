#pragma once

#include <graph/PhGraphNode.hpp>

#include <memory>

// What is new in front of a camera that stays where it is: it learns what is
// always there for `learnTime` seconds, from its first picture on and again
// with each pulse at `learn`, and then says where a picture differs from that.
// Find Blobs makes things of its `mask`.
//
// For each pixel it learns how much it varies as well, so a flickering screen
// or a noisy sensor takes more to count than a still wall. Someone who walks
// through while it learns is not taken for background; what stands there all
// the time is.
//
// `mask` (R8, the picture's size) is 255 where something is new, and all 0
// while it learns. `background` is what it holds to be always there. `ready`
// says whether it has learned.
class PhCvBackgroundNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCvBackgroundNode();
  ~PhCvBackgroundNode() override;

  float learnTime() const;
  void setLearnTime(float seconds);
  // How long something new has to stay as it is to become background. 0: it
  // never does, and only `learn` changes what is always there.
  float absorbTime() const;
  void setAbsorbTime(float seconds);
  // How far from the background a pixel has to be, in standard deviations of
  // what it varies by.
  float threshold() const;
  void setThreshold(float deviations);
  // Leaves out what is only darker, in the same colour. A grey picture (an
  // infrared camera's) has no colour to tell a shadow by, and keeps all.
  bool ignoreShadows() const;
  void setIgnoreShadows(bool ignore);
  // Pixels: smaller specks are taken out and smaller gaps closed. 0: neither.
  int clean() const;
  void setClean(int pixels);

  void process() override;

protected:
  void onStart() override;
};
