#pragma once

#include "core/PhColor.hpp"
#include "core/PhVectorPath.hpp"

#include <array>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

// What stands in the attributes of an SVG, as its specification has it written.
namespace PhSvgValues {

// The number `text` begins with, past spaces and a comma, taken off its front.
// Nothing, and nothing taken, where there is none.
std::optional<float> takeNumber(std::string_view &text);
std::vector<float> numbers(std::string_view text);

struct Lengths {
  float whole = 0.0f;     // what per cent are of
  float fontSize = 16.0f; // what em and ex are of
};
// In pixels, 96 to an inch. Nothing for what is no length ("auto").
std::optional<float> length(std::string_view text, const Lengths &of);

// A share, as 0.5 or 50%, from 0 to 1.
std::optional<float> share(std::string_view text);

// Of a hexadecimal number, a name, rgb() or hsl().
std::optional<PhColor> color(std::string_view text);

// What `transform` says, the last of it done first. What cannot be read ends
// it.
PhVectorTransform transform(std::string_view text);

// Up to where it cannot be read, as far as which it is to be drawn.
PhVectorPath path(std::string_view text);

// From its viewBox into a place `size` large at the origin, as
// `preserveAspectRatio` says.
PhVectorTransform fitted(const std::array<float, 4> &view,
                         const PhVector2f &size, std::string_view preserve);

// The parts of a text between `separator`, without the spaces around them and
// without empty ones.
std::vector<std::string_view> parts(std::string_view text, char separator);

// Of what url(#id) or #id names.
std::string_view idIn(std::string_view text);

} // namespace PhSvgValues
