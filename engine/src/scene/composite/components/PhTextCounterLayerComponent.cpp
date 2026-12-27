#include "scene/composite/components/PhTextCounterLayerComponent.hpp"

#include "core/PhCodePoints.hpp"
#include "font/PhTextLayout.hpp"
#include "font/PhTextNumber.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"

#include <algorithm>
#include <cmath>

using Counter = PhTextCounterLayerComponent;

Counter::PhTextCounterLayerComponent() { _status.setOwner(this); }

void Counter::setFrom(double from) {
  if (std::isfinite(from))
    change(_from, from, "from");
}
void Counter::setNumber(int number) {
  change(_number, std::max(number, 0), "number");
}

void Counter::lookAround() {
  const PhLayer *on = layer();
  const auto *text = on ? on->getComponent<PhTextLayerComponent>() : nullptr;
  if (!text) {
    _status.report(PhDiagnostic::info("There is no Text on this layer."));
    return;
  }
  const std::vector<char32_t> points = phDecodeUtf8(text->plainText());
  const auto numbers = PhTextNumber::in({points.data(), points.size()});
  if (numbers.empty())
    _status.report(PhDiagnostic::info(
        "Write the number it is to come to in the Text, as in 1,250,000."));
  else if (_number > std::ssize(numbers))
    _status.report(PhDiagnostic::info(
        numbers.size() == 1
            ? std::string("The Text has only one number.")
            : "The Text has only " + std::to_string(numbers.size()) +
                  " numbers."));
  else if (_number == 0 && numbers.size() > 1)
    _status.report(PhDiagnostic::ok(
        "To each of " + std::to_string(numbers.size()) + " numbers."));
  else
    _status.report(PhDiagnostic::ok(
        "To " +
        phFromCodePoints(
            numbers[static_cast<size_t>(std::max(_number, 1) - 1)].written()) +
        "."));
}

Counter::Counted Counter::counted(std::u32string_view written) const {
  Counted counted;
  size_t from = 0;
  int index = 0;
  for (const PhTextNumber &number : PhTextNumber::in(written)) {
    if (++index != _number && _number > 0)
      continue;
    counted.text += written.substr(from, number.first() - from);
    const std::u32string shown = number.between(_from, _progress);
    counted.text += shown;
    counted.places.push_back(
        {number.first(), number.count(), static_cast<uint32_t>(shown.size())});
    from = number.first() + number.count();
  }
  counted.text += written.substr(from);
  return counted;
}

std::vector<uint32_t>
Counter::Counted::moved(std::span<const uint32_t> characters) const {
  std::vector<uint32_t> all;
  size_t next = 0;
  uint32_t more = 0; // than there were, up to there; it may be less
  for (const uint32_t character : characters) {
    for (; next < places.size() &&
           places[next].first + places[next].count <= character;
         ++next)
      more += places[next].shown - places[next].count;
    if (next >= places.size() || character <= places[next].first)
      all.push_back(character + more);
  }
  return all;
}

PH_REGISTRATION {
  PhType<Counter>("TextCounterLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::RequiresComponents, "TextLayerComponent")
      .typeMeta(PhMeta::Label, "Text Counter")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Counts up or down to the number that is written in a Text, "
                "with its commas, decimals and units. Put keys on the "
                "progress.")
      .property("from", &Counter::from, &Counter::setFrom)
      .meta(PhMeta::Description, "The number it begins with.")
      .property("progress", &Counter::progress, &Counter::setProgress)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How far it is: at 1 it is what is written.")
      .property("number", &Counter::number, &Counter::setNumber)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Which of the numbers in the text counts, the first being 1. 0 is "
            "each of them.")
      .property("evenDigits", &Counter::evenDigits, &Counter::setEvenDigits)
      .meta(PhMeta::Description,
            "Gives every digit of the text the same width, so that it does not "
            "tremble while it counts.")
      .readOnlyProperty("status", &Counter::status)
      .meta(PhMeta::Transient);
}
