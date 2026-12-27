#pragma once

#include "animation/PhAnimationClip.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <memory>
#include <vector>

/**
 * @brief Clips played as one, each with so much of a say in what comes out
 *
 * One clip alone is a mix too, and plays as it is. Several go at one pace: each
 * is as far through itself as the mix is through its length, which lies between
 * theirs as they weigh. So a walk and a run put the same foot down together, if
 * both begin with it.
 *
 * A property that only some of them have is mixed of those.
 */
class PH_API PhAnimationMix {
public:
  using Clip = std::shared_ptr<const PhAnimationClip>;
  struct Part {
    Clip clip; // never null in a mix
    double weight = 1.0;
    bool operator==(const Part &) const = default;
  };

  PhAnimationMix() = default;
  PhAnimationMix(Clip clip);
  explicit PhAnimationMix(std::vector<Part> parts);

  const std::vector<Part> &parts() const { return _parts; }
  bool operator==(const PhAnimationMix &) const = default;
  // Whether it is of the same clips, whatever they weigh.
  bool isOfTheClipsOf(const PhAnimationMix &other) const;

  double length() const;
  // As soon as one of those with a say does.
  bool loop() const;

  struct Sample {
    // The first there is of its path. The mix has it.
    const PhAnimationTrack *track = nullptr;
    PhVariant value;
  };
  std::vector<Sample> sample(double time) const;

private:
  std::vector<Part> _parts;
};
