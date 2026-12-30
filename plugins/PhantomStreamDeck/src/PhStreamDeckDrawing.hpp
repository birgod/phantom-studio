#pragma once

#include <core/PhColor.hpp>
#include <core/PhImage.hpp>

#include <memory>
#include <string>

struct PhFontChoice;

// What a key or a part of the strip shows: a colour, a picture over it that
// fills it, and a text over that. With a picture the text is at the bottom,
// without one it is large and in the middle.
struct PhStreamDeckLook {
  std::string text;
  PhColor color = PhColor(0.0f, 0.0f, 0.0f);
  PhColor textColor = PhColor(1.0f, 1.0f, 1.0f);
  std::shared_ptr<const PhImage> image;
  bool framed = false; // held down

  bool operator==(const PhStreamDeckLook &other) const = default;
};

// Upright, RGB8. Without a font that is ready there is no text.
PhImage phDrawStreamDeckLook(const PhStreamDeckLook &look, int width,
                             int height, const PhFontChoice &font);
// `picture` into `canvas`, both RGB8, its left edge at `x`.
void phPlaceStreamDeckPicture(PhImage &canvas, const PhImage &picture, int x);
