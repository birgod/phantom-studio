#include "animation/PhLottieFontReader.hpp"

namespace {

class Reader final : public SfntReader {
public:
  explicit Reader(PhLottieFont *font) : SfntReader(nullptr, 0), _font(font) {}
  ~Reader() override { delete _font; }

  Result header() override {
    return _font->header(metrics.hhea, metrics.unitsPerEm)
               ? Result::Success
               : Result::InvalidArguments;
  }
  bool positioning(uint32_t left, uint32_t right, tvg::Point &out) override {
    return _font->positioning(left, right, out);
  }
  bool convert(SfntGlyph &glyph, uint32_t letter,
               tvg::RenderPath &path) override {
    return _font->convert(glyph, letter, metrics.unitsPerEm, path);
  }

private:
  PhLottieFont *_font;
};

} // namespace

SfntReader *phMakeLottieFontReader(PhLottieFont *font) {
  return new Reader(font);
}
