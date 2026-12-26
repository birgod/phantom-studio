#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhLayerModifierComponent.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Has the PhTextLayerComponent it is beside show the numbers of its text as
// they come to be what is written there, and written the same way: from 0 to
// 1,250,000 with its commas. The text itself stays as it is, and the layer as
// large as that needs.
class PH_API PhTextCounterLayerComponent : public PhLayerModifierComponent {
public:
  PhTextCounterLayerComponent();

  double from() const { return _from; }
  void setFrom(double from);
  // How far they are: at 1 they are as written. Past it they go on.
  float progress() const { return _progress; }
  void setProgress(float progress) { change(_progress, progress, "progress"); }
  // Which one of the text, the first being 1; 0 is each of them.
  int number() const { return _number; }
  void setNumber(int number);
  // Every digit of the text as wide as the widest, so that nothing moves from
  // one number to the next.
  bool evenDigits() const { return _evenDigits; }
  void setEvenDigits(bool even) { change(_evenDigits, even, "evenDigits"); }

  PhDiagnostic status() const { return _status.get(); }

  void lookAround() override;

  // What is shown of a text.
  struct PH_API Counted {
    // Where a number was among the characters, and how many there are now.
    struct Place {
      uint32_t first, count, shown;
    };
    std::u32string text;
    std::vector<Place> places;

    // Where characters of the text as written are now, without those within a
    // number. In order.
    std::vector<uint32_t> moved(std::span<const uint32_t> characters) const;
  };
  Counted counted(std::u32string_view written) const;

private:
  double _from = 0.0;
  float _progress = 0.0f;
  int _number = 0;
  bool _evenDigits = true;
  PhStatus _status;
};
