#pragma once

#include "animation/PhLottie.hpp"
#include "serialization/PhArchive.hpp"

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// What a Lottie file says of itself besides its shapes, and ThorVG does not
// tell: which values it leaves open, with its own for them, and its markers.
class PhLottieContents {
public:
  using Kind = PhLottie::Slot::Kind;
  // What a slot is for. Gradients and pictures only a theme sets.
  enum class Use {
    None,
    Number,
    Percent,
    Point,
    Color,
    Text,
    Gradient,
    Picture
  };
  using UseOf = std::function<Use(const std::string &name)>;

  PhLottieContents() = default;
  // `rate` in frames a second, `duration` in seconds.
  PhLottieContents(std::string_view json, double rate, double duration,
                   const UseOf &useOf);

  const std::vector<PhLottie::Slot> &openValues() const { return _slots; }
  // With those of a theme (themed()) as the file's own.
  std::vector<PhLottie::Slot> openValues(const PhArchive &theme) const;
  const std::vector<PhLottie::Marker> &markers() const { return _markers; }

  // What a theme (PhLottieFile::Theme::rules) makes of the animation of that
  // name, by the names of the slots, each as the "slots" of a file have it.
  // Rules for what is not in it, or is something else there, are left out.
  PhArchive themed(const PhArchive &rules, const std::string &animation) const;

  // These values, and of the others those of the theme, as
  // LottieAnimation::gen() reads them. Empty for none.
  std::string slotJson(const std::map<std::string, PhVariant> &values,
                       const PhArchive &theme) const;

private:
  void readSlots(const PhArchive &file, const UseOf &useOf);
  void readMarkers(const PhArchive &file, double rate, double duration);

  std::vector<PhLottie::Slot> _slots;
  std::vector<PhArchive> _texts; // of each slot: what else its text is
  struct Known {
    Use use = Use::None;
    size_t slot = 0; // of the ones above, if it is one
  };
  std::map<std::string, Known> _known;
  std::map<std::string, std::string> _fonts; // by their names and families
  std::vector<PhLottie::Marker> _markers;
};
