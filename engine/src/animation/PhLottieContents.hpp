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
  // What the slot of a name is for; false if for nothing that can be set.
  using KindOf = std::function<bool(const std::string &name, Kind &kind)>;

  PhLottieContents() = default;
  // `rate` in frames a second, `duration` in seconds.
  PhLottieContents(std::string_view json, double rate, double duration,
                   const KindOf &kindOf);

  const std::vector<PhLottie::Slot> &openValues() const { return _slots; }
  const std::vector<PhLottie::Marker> &markers() const { return _markers; }

  // These values as LottieAnimation::gen() reads them. Empty for none.
  std::string slotJson(const std::map<std::string, PhVariant> &values) const;

private:
  void readSlots(const PhArchive &file, const KindOf &kindOf);
  void readMarkers(const PhArchive &file, double rate, double duration);

  std::vector<PhLottie::Slot> _slots;
  std::vector<PhArchive> _texts; // of each slot: what else its text is
  std::vector<PhLottie::Marker> _markers;
};
