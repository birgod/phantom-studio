#include "scene/composite/components/PhTextLayerComponent.hpp"

#include "core/PhCodePoints.hpp"
#include "core/PhPathEdits.hpp"
#include "core/PhVectorDocument.hpp"
#include "font/PhFontSystem.hpp"
#include "font/PhTextPhrases.hpp"
#include "os/PhParallel.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhDrawing.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhTextMaterial2d.hpp"
#include "resource/font/PhFontResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhShapeParts.hpp"
#include "scene/composite/components/PhTextAnimatorLayerComponent.hpp"
#include "scene/composite/components/PhTextCounterLayerComponent.hpp"
#include "scene/composite/components/PhTextOutlineLayerComponent.hpp"
#include "scene/composite/components/PhTextPathLayerComponent.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using Style = PhTextOutlineLayerComponent::Style;

// All that is nearer than half of `width` to the edge of a letter, for a font
// size of 1.
PhGlyphMesh lineAround(const PhGlyphContours &contours, float width,
                       PhOutlines::Pen::Join join) {
  PhOutlines::Pen pen;
  pen.join = join;
  pen.tolerance = 2e-4f;
  // Parts of a letter may overlap, and have no line where they do.
  const auto edge = PhOutlines::enclosed(contours);
  auto rings = PhOutlines::grown(edge, width * 0.5f, pen);
  for (PhOutlines::Outline &inner :
       PhOutlines::grown(edge, width * -0.5f, pen)) {
    std::ranges::reverse(inner);
    rings.push_back(std::move(inner));
  }
  auto [points, indices] = PhOutlines::triangles(rings, false);
  return {std::move(points), std::move(indices)};
}

// All that is inside of a letter or nearer than half of `width` to it, for a
// font size of 1.
std::vector<PhOutlines::Outline> bodyOf(const PhGlyphContours &contours,
                                        float width,
                                        PhOutlines::Pen::Join join) {
  auto edge = PhOutlines::enclosed(contours);
  if (!(width > 0.0f))
    return edge;
  PhOutlines::Pen pen;
  pen.join = join;
  pen.tolerance = 2e-4f;
  return PhOutlines::grown(edge, width * 0.5f, pen);
}

// Outlines that enclose together all that others go over on their way `by`.
// Those are as PhOutlines::enclosed() gives them.
std::vector<PhOutlines::Outline> swept(std::vector<PhOutlines::Outline> rings,
                                       const PhVector2f &by) {
  if (!(by.norm() > 1e-6f))
    return rings;
  const size_t count = rings.size();
  for (size_t r = 0; r < count; ++r) {
    const PhOutlines::Outline ring = rings[r];
    PhOutlines::Outline &there = rings.emplace_back(ring);
    for (PhVector2f &point : there)
      point += by;
    // Whether what a side goes over is on its left.
    const auto isLeft = [&](size_t i) {
      const PhVector2f side(ring[(i + 1) % ring.size()] -
                            ring[i % ring.size()]);
      return side.x() * by.y() - side.y() * by.x() > 0.0f;
    };
    size_t begin = 0;
    while (begin < ring.size() &&
           isLeft(begin) == isLeft(begin + ring.size() - 1))
      ++begin;
    // All sides in a row that go the same way over it, as one.
    for (size_t from = begin, end = begin + ring.size(), to; from < end;
         from = to) {
      const bool left = isLeft(from);
      for (to = from + 1; to < end && isLeft(to) == left;)
        ++to;
      PhOutlines::Outline over;
      for (size_t i = from; i <= to; ++i)
        over.push_back(ring[i % ring.size()]);
      for (size_t i = to + 1; i-- > from;)
        over.push_back(PhVector2f(ring[i % ring.size()] + by));
      if (!left)
        std::ranges::reverse(over);
      rings.push_back(std::move(over));
    }
  }
  return rings;
}

// What of outlines lies in a square from 0 to 1 once they are moved by
// `places`. Nothing where that is all of them.
std::optional<std::vector<PhOutlines::Outline>>
within(std::span<const PhOutlines::Outline> rings,
       const PhVectorTransform &places) {
  constexpr float kHair = 1e-4f; // as below
  const auto isIn = [&](const PhVector2f &point) {
    const PhVector2f at = PhVectorTransforms::moved(places, point);
    return std::min(at.x(), at.y()) >= -kHair &&
           std::max(at.x(), at.y()) <= 1.0f + kHair;
  };
  if (std::ranges::all_of(rings, [&](const PhOutlines::Outline &ring) {
        return std::ranges::all_of(ring, isIn);
      }))
    return std::nullopt;
  const auto back = PhVectorTransforms::inverted(places);
  if (!back)
    return std::vector<PhOutlines::Outline>();
  PhOutlines::Outline square;
  for (const PhVector2f &corner :
       {PhVector2f(0.0f, 0.0f), PhVector2f(1.0f, 0.0f), PhVector2f(1.0f, 1.0f),
        PhVector2f(0.0f, 1.0f)})
    square.push_back(PhVectorTransforms::moved(*back, corner));
  if ((*back)[0] * (*back)[3] < (*back)[1] * (*back)[2])
    std::ranges::reverse(square);
  return PhOutlines::common(rings, std::span(&square, 1));
}

PhVectorPath pathOf(std::span<const PhOutlines::Outline> rings) {
  PhVectorPath path;
  for (const PhOutlines::Outline &ring : rings) {
    if (ring.empty())
      continue;
    path.moveTo(ring[0]);
    for (size_t i = 1; i < ring.size(); ++i)
      path.lineTo(ring[i]);
    path.close();
  }
  return path;
}

// Without points of its curves that are no further than `off` from the line
// between those that stay.
PhOutlines::Outline thinned(const PhOutlines::Outline &ring, float off) {
  constexpr size_t kLongest = 64; // of such a line, in points
  const size_t count = ring.size();
  PhOutlines::Outline kept;
  for (size_t from = 0, to; from < count; from = to) {
    kept.push_back(ring[from]);
    const PhVector2f &a = ring[from];
    const auto isStraight = [&](size_t end) {
      const PhVector2f along(ring[end % count] - a);
      const float length = along.norm();
      for (size_t i = from + 1; i < end; ++i) {
        const PhVector2f there(ring[i] - a);
        const float far = there.dot(along);
        if (!(far >= 0.0f && far <= length * length) ||
            std::abs(there.x() * along.y() - there.y() * along.x()) >
                off * length)
          return false;
      }
      return length > 0.0f;
    };
    for (to = from + 1;
         to < count && to < from + kLongest && isStraight(to + 1);)
      ++to;
  }
  return kept.size() < 3 ? ring : kept;
}

// What lies between two places on the way around a ring, 0 to 1 of its length.
PhOutlines::Outline cut(const PhOutlines::Outline &ring, float from, float to) {
  std::vector<float> far = {0.0f}; // of each point, and of the first again
  for (size_t i = 0; i < ring.size(); ++i)
    far.push_back(far.back() + (ring[(i + 1) % ring.size()] - ring[i]).norm());
  const float begins = from * far.back(), ends = to * far.back();
  PhOutlines::Outline piece;
  for (size_t i = 0; i < ring.size(); ++i) {
    const PhVector2f &a = ring[i], &b = ring[(i + 1) % ring.size()];
    const float length = far[i + 1] - far[i];
    if (!(length > 0.0f) || far[i + 1] <= begins || far[i] >= ends)
      continue;
    const auto at = [&](float there) {
      return PhVector2f(a + (b - a) * ((there - far[i]) / length));
    };
    if (piece.empty())
      piece.push_back(far[i] >= begins ? a : at(begins));
    piece.push_back(far[i + 1] <= ends ? b : at(ends));
  }
  return piece;
}

// The same as lineAround of so much of each of the edges.
PhGlyphMesh lineAlong(const PhGlyphContours &edges, float part,
                      PhTextAnimatorLayerComponent::DrawnFrom from, float width,
                      PhOutlines::Pen::Join join, float off) {
  using From = PhTextAnimatorLayerComponent::DrawnFrom;
  PhOutlines::Pen pen;
  pen.width = width;
  pen.join = join;
  pen.cap = PhOutlines::Pen::Cap::Round;
  pen.tolerance = off;
  const float begins = from == From::Start ? 0.0f
                       : from == From::End ? 1.0f - part
                                           : 0.5f - part * 0.5f;
  std::vector<PhOutlines::Outline> all;
  for (const PhOutlines::Outline &ring : edges)
    if (const auto piece = cut(ring, begins, begins + part); piece.size() > 1)
      std::ranges::move(PhOutlines::around(piece, false, pen),
                        std::back_inserter(all));
  auto [points, indices] = PhOutlines::triangles(all, false);
  return {std::move(points), std::move(indices)};
}

// What of it lies in a square from 0 to 1 once it is moved by `places`. Nothing
// where that is all of it.
std::optional<PhGlyphMesh> within(const PhGlyphMesh &mesh,
                                  const PhVectorTransform &places) {
  constexpr float kHair = 1e-4f; // for what ends right at an edge
  // How far each point is inside of one of the four edges.
  const auto depth = [&](const PhVector2f &p, int edge) {
    const PhVector2f at = PhVectorTransforms::moved(places, p);
    const float along = edge < 2 ? at.x() : at.y();
    return (edge % 2 ? 1.0f - along : along) + kHair;
  };
  std::optional<PhGlyphMesh> result;
  for (int edge = 0; edge < 4; ++edge) {
    const PhGlyphMesh &from = result ? *result : mesh;
    std::vector<float> depths;
    depths.reserve(from.vertices.size());
    for (const PhVector2f &p : from.vertices)
      depths.push_back(depth(p, edge));
    if (std::ranges::all_of(depths, [](float d) { return d >= 0.0f; }))
      continue;
    PhGlyphMesh cut;
    cut.vertices = from.vertices;
    for (size_t i = 0; i + 2 < from.indices.size(); i += 3) {
      uint32_t corners[4];
      int count = 0;
      for (int k = 0; k < 3; ++k) {
        const uint32_t a = from.indices[i + k],
                       b = from.indices[i + (k + 1) % 3];
        const bool isIn = depths[a] >= 0.0f;
        if (isIn)
          corners[count++] = a;
        if (isIn == (depths[b] >= 0.0f))
          continue;
        // Always from the one inside, so that the next triangle has the same.
        const uint32_t in = isIn ? a : b, out = isIn ? b : a;
        const PhVector2f &p = from.vertices[in], &q = from.vertices[out];
        corners[count++] = static_cast<uint32_t>(cut.vertices.size());
        cut.vertices.push_back(PhVector2f(
            p + (q - p) * (depths[in] / (depths[in] - depths[out]))));
      }
      for (int k = 2; k < count; ++k)
        cut.indices.insert(cut.indices.end(),
                           {corners[0], corners[k - 1], corners[k]});
    }
    if (cut.indices.empty())
      return PhGlyphMesh();
    result = std::move(cut);
  }
  return result;
}

// The smallest rectangle around it, and `more` on every side.
PhGlyphMesh boxAround(const PhGlyphMesh &mesh, float more) {
  if (mesh.vertices.empty())
    return {};
  PhVector2f least = mesh.vertices[0], most = least;
  for (const PhVector2f &p : mesh.vertices) {
    least = {std::min(least.x(), p.x()), std::min(least.y(), p.y())};
    most = {std::max(most.x(), p.x()), std::max(most.y(), p.y())};
  }
  least -= PhVector2f(more, more);
  most += PhVector2f(more, more);
  return {{least, {most.x(), least.y()}, most, {least.x(), most.y()}},
          {0, 1, 2, 0, 2, 3}};
}

double areaOf(std::span<const PhOutlines::Outline> rings) {
  double area = 0.0;
  for (const PhOutlines::Outline &ring : rings)
    for (size_t i = 0; i < ring.size(); ++i) {
      const PhVector2f &a = ring[i], &b = ring[(i + 1) % ring.size()];
      area += (static_cast<double>(a.x()) * b.y() -
               static_cast<double>(b.x()) * a.y()) *
              0.5;
    }
  return std::abs(area);
}

// Of the whole letter: its parts, which may lie over one another, as one.
PhVectorPath outlineOf(const PhFontFace &face, PhGlyph glyph) {
  const PhGlyphContours &contours = face.glyphContours(glyph);
  const double area = areaOf(PhOutlines::enclosed(contours));
  PhVectorPath path = face.glyphPath(glyph);
  if (areaOf(contours) <= area * 1.0001 + 1e-6)
    return path;
  return PhPathEdits::combined(std::span(&path, 1),
                               PhPathEdits::Operation::Union, 1e-4f);
}

// Shapes of plain colours that are all as see-through: faded as one instead,
// so that they are not more opaque where they lie over one another.
void fadeAsOne(PhVectorDocument::Node &group) {
  const auto paintOf = [](auto &node) {
    return node.fill ? &*node.fill : node.stroke ? &*node.stroke : nullptr;
  };
  std::optional<float> opacity;
  for (const auto &child : group.children) {
    const auto *paint = paintOf(child);
    if (!paint || (child.fill && child.stroke) || !paint->stops.empty() ||
        paint->color.a != opacity.value_or(paint->color.a))
      return;
    opacity = paint->color.a;
  }
  if (!opacity || !(*opacity < 1.0f))
    return;
  for (auto &child : group.children)
    paintOf(child)->color.a = 1.0f;
  group.opacity = *opacity;
}

// How much of the room that a line does not need is before it.
float partBefore(PhTextAlign align) {
  return align == PhTextAlign::Left     ? 0.0f
         : align == PhTextAlign::Center ? 0.5f
                                        : 1.0f;
}

// From where to where the line or the letter that each glyph is of goes, along
// the line.
std::vector<std::pair<float, float>> spansOf(const PhTextLayout &layout,
                                             bool isOfLines) {
  const auto &glyphs = layout.glyphs;
  std::vector<std::pair<float, float>> spans(glyphs.size());
  for (size_t from = 0, to; from < glyphs.size(); from = to) {
    std::optional<std::pair<float, float>> span;
    for (to = from;
         to < glyphs.size() && glyphs[to].line == glyphs[from].line &&
         (isOfLines || glyphs[to].cluster == glyphs[from].cluster);
         ++to) {
      const PhPositionedGlyph &glyph = glyphs[to];
      if (glyph.isRuby)
        continue;
      const auto [least, most] =
          std::minmax({glyph.along, glyph.along + glyph.advance});
      span = span ? std::pair(std::min(span->first, least),
                              std::max(span->second, most))
                  : std::pair(least, most);
    }
    const float at = span ? span->first : glyphs[from].along;
    // A mark by itself may take no room.
    if (!span || !(span->second - at > 1e-3f))
      span = {at - 0.5f, at + 0.5f};
    std::fill(spans.begin() + static_cast<ptrdiff_t>(from),
              spans.begin() + static_cast<ptrdiff_t>(to), *span);
  }
  return spans;
}
// How high the lines are, or how wide where they go down: as high as the text
// where that is one.
float heightOfLines(const PhTextLayout &layout) {
  return std::max(layout.isVertical
                      ? layout.width - layout.firstMiddle + layout.lastBaseline
                      : layout.height + layout.lastBaseline,
                  1e-3f);
}
bool isBlank(const PhPositionedGlyph &glyph) {
  return phIsSpace(glyph.codepoint);
}

// Each takes as long as some ten thousands of pixels do.
template <typename Work> void eachLetter(size_t count, const Work &work) {
  constexpr int kPixelsOfALetter = 25000;
  const int most = static_cast<int>(std::min<size_t>(count, 50000));
  phParallelRows(kPixelsOfALetter, most, [&](int first, int last) {
    for (int i = first; i < last; ++i)
      work(static_cast<size_t>(i));
  });
}

// What a letter is drawn in: so much of the gradient of the text and of how
// opaque that is, where it has one, and a colour added to it.
struct Ink {
  PhColor color;
  float kept = 0.0f, keptOpacity = 0.0f;

  bool operator==(const Ink &) const = default;
  float opacity() const { // never NaN
    return std::max(0.0f, color.a) + std::max(0.0f, keptOpacity);
  }
  bool isSeen() const { return color.a > 0.0f || keptOpacity > 0.0f; }
  Ink faded(float by) const {
    Ink made = *this;
    made.color.a *= by;
    made.keptOpacity *= by;
    return made;
  }
};

} // namespace

struct PhTextLayerComponent::Impl {
  PhLayer *connectedLayer = nullptr; // whose size changes are listened to
  std::string text;
  int fontSize = 32;
  PhTextAlign align = PhTextAlign::Left;
  float lineSpacing = 1.0f;
  float letterSpacing = 0.0f;
  float wrapLength = 0.0f;
  bool wrapsAtPhrases = false;
  bool isJustified = false;
  bool closesUpPunctuation = false;
  bool hangsPunctuation = false;
  bool readsRuby = false;
  // The text as it is shown, and what is over it.
  std::optional<PhRubyText> read;
  const PhRubyText &shown() {
    if (!read)
      read = readsRuby ? phReadRuby(text) : PhRubyText{text, {}};
    return *read;
  }
  bool isVertical = false;
  int uprightDigits = 2;
  PhTextLayout layout;
  int lineCount = 0; // of the text as it is written
  // Of what is laid out, where that is something else than the text.
  std::optional<PhTextCounterLayerComponent::Counted> counted;
  uint64_t countedRevision = 0; // of what counted; 0 where nothing does
  PhVector2f contentSize{0.0f, 0.0f};
  float capHeight = 0.0f; // of the font, for a size of 1
  // Where its phrases begin, once anything has asked: it takes longer than all
  // else that is done to it in a frame.
  std::optional<std::vector<uint32_t>> phrases;
  // Those of what is laid out.
  std::vector<uint32_t> shownPhrases() {
    if (!phrases) {
      const std::vector<char32_t> points = phDecodeUtf8(shown().text);
      phrases = phPhraseStarts({points.data(), points.size()});
    }
    return counted ? counted->moved(*phrases) : *phrases;
  }

  PhRef<PhFontResource> font;
  PhRef<PhFontResource> fallbackFont;
  float fallbackSize = 1.0f;
  float fallbackOffset = 0.0f;
  // The face the layout and the glyphs are from: held, so a face chosen
  // meanwhile cannot close it under them, and compared, so the text is laid
  // out again in the new one.
  std::shared_ptr<const PhFontFace> laidOutWith;
  PhFontChoice laidOutAs; // with that as its face
  PhFontChoice choice() const {
    return phFontChoiceOf(font.get(), fallbackFont.get(), fallbackSize,
                          fallbackOffset);
  }
  uint64_t fontsRevision = 0; // of those there were for what it has not
  const PhFontFace &faceOf(const PhPositionedGlyph &glyph) const {
    return layout.faceOf(glyph, *laidOutWith);
  }
  uint64_t keyOf(const PhPositionedGlyph &glyph) const {
    return faceOf(glyph).keyOf(glyph.glyph);
  }
  PhTextMaterial2d material;                           // holds the fill colour
  PhShapePaint paint{PhColor(1.0f, 1.0f, 1.0f, 1.0f)}; // and this a gradient
  // From a glyph's outline to where it is written, on the layer's [0,1] frame.
  PhVectorTransform home(const PhPositionedGlyph &glyph) const {
    const float size = static_cast<float>(fontSize);
    const auto &[a, b, c, d] = glyph.shape;
    return inLayer({a * size, b * size, c * size, d * size, glyph.x * size,
                    glyph.y * size});
  }
  // The same of what is in pixels, from the first line's baseline on.
  PhVectorTransform inLayer(const PhVectorTransform &places) const {
    const float w = contentSize.x(), h = contentSize.y();
    const float top = layout.top * static_cast<float>(fontSize);
    return {places[0] / w, places[1] / h, places[2] / w,
            places[3] / h, places[4] / w, places[5] / h + 1.0f - top / h};
  }
  Ink inkOf(const PhTextAnimatorLayerComponent::Letter &letter) const {
    if (paint.fill() == Fill::None)
      return {PhColor(0.0f, 0.0f, 0.0f, 0.0f)};
    if (paint.hasGradient())
      return {letter.color, letter.kept, letter.keptOpacity};
    return {letter.color};
  }
  GradientOver over = GradientOver::Text; // that gradient goes
  GradientOver overOf(const PhShapePaint &of) const {
    if (&of == &paint)
      return over;
    const auto line = std::ranges::find_if(
        around, [&](const Outline &each) { return each.paint.get() == &of; });
    return line == around.end() ? outline.over : line->over;
  }
  // What a gradient over each line, and over each letter, is made for: the
  // longest line, and a letter as wide as they are on average, for a font size
  // of 1. Those of the text as it is written, or they would change with a
  // number that counts.
  PhVector2f lineSize{0.0f, 0.0f}, letterSize{0.0f, 0.0f};
  void measureParts();
  PhVector2f sizeOver(GradientOver over) const {
    const PhVector2f &size =
        over == GradientOver::Lines ? lineSize : letterSize;
    return over == GradientOver::Text
               ? contentSize
               : PhVector2f(size * static_cast<float>(fontSize));
  }
  void updatePaint(PhShapePaint &of) { of.update(sizeOver(overOf(of))); }
  // The line or the letter each glyph is of, on the layer's [0,1] frame.
  std::vector<PhRectf> partsOver(GradientOver over) const;
  // From there to the frame of that part: how a gradient over it has it. None
  // for one over all of the text.
  using ToParts = std::vector<PhVectorTransform>;
  ToParts toPartsOver(GradientOver over) const;
  // Those of every gradient there is, made once they are asked for.
  class Parts {
  public:
    explicit Parts(const Impl &of) : _of(of) {}
    PhVectorTransform in(const PhShapePaint &paint,
                         const PhVectorTransform &home, size_t glyph) {
      const GradientOver over = _of.overOf(paint);
      if (over == GradientOver::Text)
        return home;
      auto &all = _all[static_cast<size_t>(over)];
      if (!all)
        all = _of.toPartsOver(over);
      return glyph < all->size()
                 ? PhVectorTransforms::joined(home, (*all)[glyph])
                 : home;
    }

  private:
    const Impl &_of;
    std::array<std::optional<ToParts>, 3> _all;
  };
  // Where letters have colours of their own, which are then in the shape.
  PhDrawingMaterial2d letterMaterial;
  PhShape2d shape; // glyph triangles normalized to the node [0,1] frame
  uint64_t revision = 0;
  std::vector<PhVectorTransform> parts; // of the layer, as shownParts() has it
  std::optional<PhLayerFrame> frame;    // around them, along a path

  // Of each letter there was (PhFontFace::keyOf), for a font size of 1, and
  // what they are made for.
  struct Lines {
    std::shared_ptr<const PhFontFace> face;
    float width = 0.0f;
    float othersSize = 1.0f; // PhTextLayout::othersSize
    Join join = Join::Round;
    Style style = Style::Line;
    std::unordered_map<uint64_t, PhGlyphMesh> of;
    // For an extrusion what is swept, and that of each letter there is.
    std::unordered_map<uint64_t, std::vector<PhOutlines::Outline>> bodies;
    struct Swept {
      uint64_t key = 0;
      PhVector2f by{0.0f, 0.0f};
      std::optional<PhGlyphMesh> mesh;
      bool isCut = false; // and so of no use where it is another part
    };
    std::vector<Swept> swept;
  };
  // A line around all of the letters.
  struct Outline {
    const PhTextOutlineLayerComponent *by = nullptr; // null for its own
    float width = 0.0f; // along with those that lie on it
    Join join = Join::Round;
    Style style = Style::Line;
    PhVector2f offset{0.0f, 0.0f};
    PhTextMaterial2d solid;              // holds its colour
    std::shared_ptr<PhShapePaint> paint; // and this a gradient
    GradientOver over = GradientOver::Text;
    bool isMixed = false; // as it is drawn
    PhShape2d shape;
    const PhShapePaint *gradient = nullptr; // on that
    // Whether its letters look differently in it, and any is see-through.
    bool isVaried = false, isFaint = false;
    Overlay::Overlaps overlaps() const {
      const auto isFaded = [](const auto &stop) { return stop.color.a < 1.0f; };
      return isVaried || isFaint ||
                     (gradient ? std::ranges::any_of(
                                     gradient->material.paint.stops, isFaded)
                               : solid.color.a < 1.0f)
                 ? Overlay::Overlaps::First
                 : Overlay::Overlaps::FirstIfFaded;
    }
    Lines lines;
  };
  Outline outline; // its own
  bool outlineBehind = true;
  bool hasOutline() const {
    return outline.width > 0.0f && outline.paint->fill() != Fill::None;
  }
  std::vector<Outline> around; // those beside it, from the inside out
  float aroundWidth = 0.0f;    // of all of them
  // Brings those up to date with what there is.
  void surround(std::span<const PhTextOutlineLayerComponent *const> components);
  float wholeWidth() const {
    return (hasOutline() ? outline.width : 0.0f) + aroundWidth;
  }
  // How far that is moved with a letter, in pixels.
  PhVector2f offsetOf(const Outline &line, const PhPositionedGlyph &glyph,
                      const PhVectorTransform &places) const {
    const auto areaOf = [](const PhVectorTransform &of) {
      return std::abs(of[0] * of[3] - of[1] * of[2]);
    };
    const auto &[a, b, c, d] = glyph.shape;
    const float size = static_cast<float>(fontSize);
    const float whole = areaOf({a, b, c, d, 0.0f, 0.0f}) * size * size;
    return whole > 0.0f
               ? PhVector2f(line.offset * std::sqrt(areaOf(places) / whole))
               : line.offset;
  }
  // What of an extruded letter is to be swept, and how far, for a font size of
  // 1. Nothing where it is squeezed to a line.
  struct Sweep {
    std::vector<PhOutlines::Outline> rings;
    PhVector2f by;
    bool isCut = false; // by its windows
  };
  std::optional<Sweep>
  sweepOf(const Outline &line, const PhPositionedGlyph &glyph,
          const PhVectorTransform &places,
          std::span<const PhVectorTransform> windows) const;
  // Makes the meshes of all letters of an extrusion.
  struct Placed {
    PhVectorTransform places;
    std::span<const PhVectorTransform> windows;
    bool isSeen = true;
  };
  void extrude(Outline &line, std::span<const Placed> letters);
  Ink inkOf(const Outline &line,
            const PhTextAnimatorLayerComponent::Letter &letter) const {
    const bool isMixed = line.paint->hasGradient();
    if (!line.by)
      return isMixed ? Ink{letter.outlineColor, letter.outlineKept,
                           letter.outlineKeptOpacity}
                     : Ink{letter.outlineColor};
    return isMixed ? Ink{PhColor(0.0f, 0.0f, 0.0f, 0.0f), 1.0f, letter.opacity}
                   : Ink{line.paint->color()}.faded(letter.opacity);
  }
  std::vector<Overlay> overlays; // as they were last asked for
  // Of all letters of the layout, or of those of them that `letters` has with
  // their whole outline and not yet all of what is inside.
  void
  makeLines(Outline &line, float width,
            std::span<const PhTextAnimatorLayerComponent::Letter> letters = {});
  // Less than can be seen, for what is made anew in every frame: that takes
  // many times as long with all the points a letter has.
  float leastSeen() const {
    return std::clamp(0.0625f / static_cast<float>(fontSize), 1e-4f, 1e-3f);
  }
  // The edges of those of which a part is drawn, for a font size of 1.
  struct Edges {
    std::shared_ptr<const PhFontFace> face;
    float off = 0.0f; // at most
    std::unordered_map<uint64_t, PhGlyphContours> of;
  } edges;
  // The line so far around each letter that is on its way, of that width.
  std::unordered_map<size_t, PhGlyphMesh>
  makeParts(std::span<const PhTextAnimatorLayerComponent::Letter> letters,
            float width, Join join);

  // Where each letter is and what it looks like, with what `by` does to it.
  std::vector<PhTextAnimatorLayerComponent::Letter>
  arrange(std::span<const PhTextAnimatorLayerComponent *const> by,
          const PhVector2f &pivot);

  std::vector<const PhTextAnimatorLayerComponent *> animators;
  const PhTextPathLayerComponent *path = nullptr; // with one to run along
  // Of all of these, as the shape is of them.
  std::vector<uint64_t> arranged;

  PhSignal<PhPropertyChangeEvent>::ConnectionId nodeSizeConnection = 0;
  bool syncingLayerSize = false;
  bool layoutDirty = true;
  bool dirty = true;

  // A text along a path is one line as long as it is.
  bool wraps() const { return wrapLength > 0.0f && !path; }
};

void PhTextLayerComponent::Impl::surround(
    std::span<const PhTextOutlineLayerComponent *const> components) {
  // By what is held here: another component may be where one was.
  if (!std::ranges::equal(components, around, {},
                          &PhTextOutlineLayerComponent::look,
                          &Outline::paint)) {
    around.clear();
    for (const auto *component : components) {
      Outline &line = around.emplace_back();
      line.by = component;
      line.paint = component->look();
    }
    dirty = true;
  }
  const float within = hasOutline() ? outline.width : 0.0f;
  aroundWidth = 0.0f;
  for (Outline &line : around) {
    aroundWidth += line.by->lineWidth();
    const float width = within + aroundWidth;
    const bool isMixed = line.paint->hasGradient();
    if (line.width != width || line.join != line.by->lineJoin() ||
        line.style != line.by->style() || line.offset != line.by->offset() ||
        line.isMixed != isMixed || line.over != line.by->gradientOver() ||
        // Letters with colours of their own have it in the shape.
        (line.shape.layout == PhVertexLayout2d::PosPaint &&
         line.solid.color != line.paint->color()))
      dirty = true;
    line.width = width;
    line.join = line.by->lineJoin();
    line.style = line.by->style();
    line.offset = line.by->offset();
    line.isMixed = isMixed;
    line.over = line.by->gradientOver();
    line.solid.color = line.paint->color();
  }
}

void PhTextLayerComponent::Impl::measureParts() {
  const float height = heightOfLines(layout);
  const auto sized = [&](float length) {
    return layout.isVertical ? PhVector2f(height, length)
                             : PhVector2f(length, height);
  };
  float longest = 0.0f;
  for (const auto &[from, to] : spansOf(layout, true))
    longest = std::max(longest, to - from);
  const auto spans = spansOf(layout, false);
  float all = 0.0f;
  int count = 0;
  for (size_t i = 0; i < spans.size(); ++i)
    if (!layout.glyphs[i].isRuby && !isBlank(layout.glyphs[i]) &&
        (i == 0 || spans[i] != spans[i - 1])) {
      all += spans[i].second - spans[i].first;
      ++count;
    }
  lineSize = sized(longest > 0.0f ? longest : height);
  letterSize = sized(count > 0 ? all / static_cast<float>(count) : height);
}

std::vector<PhRectf>
PhTextLayerComponent::Impl::partsOver(GradientOver over) const {
  std::vector<PhRectf> parts;
  if (over == GradientOver::Text || !(layout.width > 0.0f) ||
      !(layout.height > 0.0f))
    return parts;
  const float high = heightOfLines(layout);
  const auto spans = spansOf(layout, over == GradientOver::Lines);
  parts.reserve(spans.size());
  for (size_t i = 0; i < spans.size(); ++i) {
    const auto &[from, to] = spans[i];
    const float baseline = layout.glyphs[i].baseline;
    if (layout.isVertical)
      parts.emplace_back((baseline + layout.width - layout.firstMiddle - high) /
                             layout.width,
                         1.0f - to / layout.height, high / layout.width,
                         (to - from) / layout.height);
    else
      parts.emplace_back(from / layout.width,
                         1.0f + (baseline - high) / layout.height,
                         (to - from) / layout.width, high / layout.height);
  }
  return parts;
}

PhTextLayerComponent::Impl::ToParts
PhTextLayerComponent::Impl::toPartsOver(GradientOver over) const {
  ToParts all;
  for (const PhRectf &part : partsOver(over))
    all.push_back({1.0f / part.width(), 0.0f, 0.0f, 1.0f / part.height(),
                   -part.x() / part.width(), -part.y() / part.height()});
  return all;
}

void PhTextLayerComponent::Impl::makeLines(
    Outline &line, float width,
    std::span<const PhTextAnimatorLayerComponent::Letter> letters) {
  Lines &lines = line.lines;
  width /= static_cast<float>(fontSize);
  if (lines.face != laidOutWith || lines.width != width ||
      lines.othersSize != layout.othersSize || lines.join != line.join ||
      lines.style != line.style)
    lines = {.face = laidOutWith,
             .width = width,
             .othersSize = layout.othersSize,
             .join = line.join,
             .style = line.style};
  struct Missing {
    const PhGlyphContours *contours;
    float width; // which is as wide around all, however large they are
    PhGlyphMesh *line;
    std::vector<PhOutlines::Outline> *body;
  };
  std::vector<Missing> missing;
  for (size_t i = 0; i < layout.glyphs.size(); ++i) {
    if (!letters.empty() &&
        (letters[i].drawn < PhTextAnimatorLayerComponent::kOutlined ||
         letters[i].drawn >= 1.0f))
      continue;
    const PhPositionedGlyph &glyph = layout.glyphs[i];
    const uint64_t key = keyOf(glyph);
    if (const auto [at, isNew] = lines.of.try_emplace(key); isNew)
      missing.push_back(
          {&faceOf(glyph).glyphContours(glyph.glyph),
           width / layout.sizeOf(glyph), &at->second,
           line.style == Style::Extrusion ? &lines.bodies[key] : nullptr});
  }
  // Where the width moves that is all of them in every frame.
  eachLetter(missing.size(), [&](size_t i) {
    const auto &[contours, wide, mesh, body] = missing[i];
    if (line.style == Style::Line) {
      *mesh = lineAround(*contours, wide, line.join);
      return;
    }
    auto rings = bodyOf(*contours, wide, line.join);
    if (body) {
      for (const PhOutlines::Outline &ring : rings)
        body->push_back(thinned(ring, leastSeen()));
      return;
    }
    auto [points, indices] = PhOutlines::triangles(rings, false);
    *mesh = {std::move(points), std::move(indices)};
  });
}

std::optional<PhTextLayerComponent::Impl::Sweep>
PhTextLayerComponent::Impl::sweepOf(
    const Outline &line, const PhPositionedGlyph &glyph,
    const PhVectorTransform &places,
    std::span<const PhVectorTransform> windows) const {
  const auto back = PhVectorTransforms::inverted(places);
  if (!back)
    return std::nullopt;
  const PhVector2f far = offsetOf(line, glyph, places);
  Sweep sweep{line.lines.bodies.at(keyOf(glyph)),
              PhVector2f((*back)[0] * far.x() + (*back)[2] * far.y(),
                         (*back)[1] * far.x() + (*back)[3] * far.y())};
  if (!std::isfinite(sweep.by.x()) || !std::isfinite(sweep.by.y()))
    return std::nullopt;
  for (const PhVectorTransform &window : windows) {
    const auto toWindow = PhVectorTransforms::inverted(window);
    if (!toWindow)
      return std::nullopt;
    if (auto less = within(sweep.rings,
                           PhVectorTransforms::joined(places, *toWindow))) {
      sweep.rings = std::move(*less);
      sweep.isCut = true;
    }
  }
  return sweep;
}

void PhTextLayerComponent::Impl::extrude(Outline &line,
                                         std::span<const Placed> letters) {
  constexpr float kSame = 1e-4f; // of a font size of 1
  auto &meshes = line.lines.swept;
  meshes.resize(letters.size());
  eachLetter(letters.size(), [&](size_t i) {
    if (!letters[i].isSeen)
      return;
    const PhPositionedGlyph &glyph = layout.glyphs[i];
    const uint64_t key = keyOf(glyph);
    auto sweep = sweepOf(line, glyph, letters[i].places, letters[i].windows);
    Lines::Swept &made = meshes[i];
    if (!sweep) {
      made = {};
      return;
    }
    if (made.mesh && !made.isCut && !sweep->isCut && made.key == key &&
        (made.by - sweep->by).norm() < kSame)
      return;
    auto [points, indices] =
        PhOutlines::triangles(swept(std::move(sweep->rings), sweep->by), false);
    made = {key, sweep->by, PhGlyphMesh{std::move(points), std::move(indices)},
            sweep->isCut};
  });
}

std::unordered_map<size_t, PhGlyphMesh> PhTextLayerComponent::Impl::makeParts(
    std::span<const PhTextAnimatorLayerComponent::Letter> letters, float width,
    Join join) {
  width /= static_cast<float>(fontSize);
  const float off = leastSeen();
  if (edges.face != laidOutWith || edges.off != off)
    edges = {laidOutWith, off, {}};
  std::unordered_map<size_t, PhGlyphMesh> parts;
  std::vector<std::pair<size_t, PhGlyphMesh *>> under;
  std::vector<std::pair<const PhGlyphContours *, PhGlyphContours *>> missing;
  for (size_t i = 0; i < letters.size(); ++i) {
    if (letters[i].drawn <= 0.0f ||
        letters[i].drawn >= PhTextAnimatorLayerComponent::kOutlined)
      continue;
    under.emplace_back(i, &parts[i]);
    const PhPositionedGlyph &glyph = layout.glyphs[i];
    if (const auto [at, isNew] = edges.of.try_emplace(keyOf(glyph)); isNew)
      missing.emplace_back(&faceOf(glyph).glyphContours(glyph.glyph),
                           &at->second);
  }
  eachLetter(missing.size(), [&](size_t i) {
    for (const auto &ring : PhOutlines::enclosed(*missing[i].first))
      missing[i].second->push_back(thinned(ring, off));
  });
  eachLetter(under.size(), [&](size_t i) {
    const auto &[which, mesh] = under[i];
    const auto &letter = letters[which];
    *mesh = lineAlong(edges.of.at(keyOf(layout.glyphs[which])),
                      letter.drawn / PhTextAnimatorLayerComponent::kOutlined,
                      letter.drawnFrom,
                      width / layout.sizeOf(layout.glyphs[which]), join, off);
  });
  return parts;
}

std::vector<PhTextAnimatorLayerComponent::Letter>
PhTextLayerComponent::Impl::arrange(
    std::span<const PhTextAnimatorLayerComponent *const> by,
    const PhVector2f &pivot) {
  std::vector<uint32_t> phrases;
  if (std::ranges::any_of(by, [](const auto *animator) {
        return animator->unit() == PhTextAnimatorLayerComponent::Unit::Phrases;
      }))
    phrases = shownPhrases();
  std::vector<PhRectf> covers;
  if (std::ranges::any_of(
          by, [](const auto *animator) { return animator->masked(); }))
    for (const PhPositionedGlyph &glyph : layout.glyphs) {
      const std::vector<PhVector2f> &all =
          faceOf(glyph).glyphMesh(glyph.glyph).vertices;
      PhRectf &cover = covers.emplace_back();
      if (!all.empty())
        cover = PhRectf(all.front(), {0.0f, 0.0f});
      for (const PhVector2f &p : all)
        cover.expand(p);
    }
  const float size = static_cast<float>(fontSize);
  const PhTextAnimatorLayerComponent::Text text{
      .layout = layout,
      .align = align,
      .fontSize = size,
      .capHeight = capHeight,
      // What is added to a gradient is all that is asked for then.
      .color = paint.hasGradient() ? PhColor(0.0f, 0.0f, 0.0f, 0.0f)
                                   : material.color,
      .outlineColor = outline.paint->hasGradient()
                          ? PhColor(0.0f, 0.0f, 0.0f, 0.0f)
                          : outline.solid.color,
      .phrases = phrases,
      .covers = covers,
      .beyond = wholeWidth() * 0.5f};
  auto letters = PhTextAnimatorLayerComponent::arranged(text, by);
  if (path)
    path->lead(letters, text,
               {-pivot.x() * contentSize.x(),
                (1.0f - pivot.y()) * contentSize.y() - layout.top * size});
  return letters;
}

PhTextLayerComponent::PhTextLayerComponent() : _impl(std::make_unique<Impl>()) {
  _impl->paint.material.isMixed = true;
  _impl->outline.paint =
      std::make_shared<PhShapePaint>(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  _impl->outline.paint->material.isMixed = true;
  _impl->outline.solid.color = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
}
PhTextLayerComponent::~PhTextLayerComponent() = default;

void PhTextLayerComponent::onOwnerChanged() {
  if (auto *oldNode = _impl->connectedLayer;
      oldNode && _impl->nodeSizeConnection != 0)
    oldNode->propertyChanged().disconnect(_impl->nodeSizeConnection);
  _impl->nodeSizeConnection = 0;
  _impl->connectedLayer = layer();
  auto *node = _impl->connectedLayer;
  if (!node)
    return;

  // An external resize (gizmo) refits fontSize so the text scales to the box.
  _impl->nodeSizeConnection = node->propertyChanged().connect(
      [this](const PhPropertyChangeEvent &event) {
        if (event.propertyPath != "size" || _impl->syncingLayerSize)
          return;
        syncTextToLayer();
      });
  if (updateLayout())
    syncLayerSize();
}

void PhTextLayerComponent::setText(const std::string &text) {
  if (_impl->text == text)
    return;
  _impl->text = text;
  _impl->phrases.reset();
  _impl->read.reset();
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("text");
}
const std::string &PhTextLayerComponent::text() const { return _impl->text; }

void PhTextLayerComponent::setFontSize(int pixelSize) {
  pixelSize = std::max(1, pixelSize);
  if (_impl->fontSize == pixelSize)
    return;
  _impl->fontSize = pixelSize;
  _impl->dirty = true;
  if (_impl->wraps())
    _impl->layoutDirty = true;
  if (updateLayout()) {
    updateContentSize();
    syncLayerSize();
  }
  notifyPropertyChanged("fontSize");
}
int PhTextLayerComponent::fontSize() const { return _impl->fontSize; }

void PhTextLayerComponent::setColor(const PhColor &color) {
  if (_impl->material.color == color)
    return;
  _impl->material.color = color;
  // Letters with colours of their own have it in the shape.
  if (!_impl->animators.empty())
    _impl->dirty = true;
  notifyPropertyChanged("color");
}
PhColor PhTextLayerComponent::color() const { return _impl->material.color; }

void PhTextLayerComponent::setFill(Fill fill) {
  if (!_impl->paint.setFill(fill))
    return;
  _impl->dirty = true;
  notifyPropertyChanged("fill");
}
PhTextLayerComponent::Fill PhTextLayerComponent::fill() const {
  return _impl->paint.fill();
}
bool PhTextLayerComponent::hasGradient() const {
  return _impl->paint.hasGradient();
}
bool PhTextLayerComponent::isGradientRound() const {
  return _impl->paint.isRound();
}
bool PhTextLayerComponent::hasGradientEnds() const {
  return _impl->paint.hasEnds();
}
void PhTextLayerComponent::setFillGradient(const PhGradient &gradient) {
  if (_impl->paint.setGradient(gradient))
    notifyPropertyChanged("fillGradient");
}
PhGradient PhTextLayerComponent::fillGradient() const {
  return _impl->paint.gradient();
}
void PhTextLayerComponent::setGradientStart(const PhVector2f &at) {
  if (_impl->paint.setStart(at))
    notifyPropertyChanged("gradientStart");
}
PhVector2f PhTextLayerComponent::gradientStart() const {
  return _impl->paint.start();
}
void PhTextLayerComponent::setGradientEnd(const PhVector2f &at) {
  if (_impl->paint.setEnd(at))
    notifyPropertyChanged("gradientEnd");
}
PhVector2f PhTextLayerComponent::gradientEnd() const {
  return _impl->paint.end();
}
void PhTextLayerComponent::setGradientFocus(const PhVector2f &at) {
  if (_impl->paint.setFocus(at))
    notifyPropertyChanged("gradientFocus");
}
PhVector2f PhTextLayerComponent::gradientFocus() const {
  return _impl->paint.focus();
}
void PhTextLayerComponent::setGradientAspect(float aspect) {
  if (_impl->paint.setAspect(aspect))
    notifyPropertyChanged("gradientAspect");
}
float PhTextLayerComponent::gradientAspect() const {
  return _impl->paint.aspect();
}
void PhTextLayerComponent::setGradientSpread(Spread spread) {
  if (_impl->paint.setSpread(spread))
    notifyPropertyChanged("gradientSpread");
}
PhTextLayerComponent::Spread PhTextLayerComponent::gradientSpread() const {
  return _impl->paint.spread();
}
void PhTextLayerComponent::setGradientOffset(float offset) {
  if (_impl->paint.setOffset(offset))
    notifyPropertyChanged("gradientOffset");
}
float PhTextLayerComponent::gradientOffset() const {
  return _impl->paint.offset();
}
void PhTextLayerComponent::setGradientOver(GradientOver over) {
  if (_impl->over == over)
    return;
  _impl->over = over;
  _impl->dirty = true;
  notifyPropertyChanged("gradientOver");
}
PhTextLayerComponent::GradientOver PhTextLayerComponent::gradientOver() const {
  return _impl->over;
}
std::optional<PhTextLayerComponent::GradientPart>
PhTextLayerComponent::gradientPart(GradientOver over) const {
  const auto parts = _impl->partsOver(over);
  const auto &glyphs = _impl->layout.glyphs;
  std::optional<size_t> first;
  for (size_t i = 0; i < parts.size(); ++i)
    if (!glyphs[i].isRuby && !isBlank(glyphs[i]) &&
        (!first || glyphs[i].cluster < glyphs[*first].cluster))
      first = i;
  return first
             ? std::optional(GradientPart{parts[*first], _impl->sizeOver(over)})
             : std::nullopt;
}

void PhTextLayerComponent::setAlign(PhTextAlign align) {
  if (_impl->align == align)
    return;
  _impl->align = align;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("align");
}
PhTextAlign PhTextLayerComponent::align() const { return _impl->align; }

void PhTextLayerComponent::setLineSpacing(float spacing) {
  spacing = std::max(0.01f, spacing);
  if (std::abs(_impl->lineSpacing - spacing) < 1e-6f)
    return;
  _impl->lineSpacing = spacing;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("lineSpacing");
}
float PhTextLayerComponent::lineSpacing() const { return _impl->lineSpacing; }

void PhTextLayerComponent::setLetterSpacing(float spacing) {
  if (!std::isfinite(spacing) ||
      std::abs(_impl->letterSpacing - spacing) < 1e-6f)
    return;
  _impl->letterSpacing = spacing;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("letterSpacing");
}
float PhTextLayerComponent::letterSpacing() const {
  return _impl->letterSpacing;
}

void PhTextLayerComponent::setWrapLength(float length) {
  length = std::max(length, 0.0f);
  if (!std::isfinite(length) || _impl->wrapLength == length)
    return;
  _impl->wrapLength = length;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("wrapLength");
}
float PhTextLayerComponent::wrapLength() const { return _impl->wrapLength; }

void PhTextLayerComponent::setWrapsAtPhrases(bool wraps) {
  if (_impl->wrapsAtPhrases == wraps)
    return;
  _impl->wrapsAtPhrases = wraps;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("wrapAtPhrases");
}
bool PhTextLayerComponent::wrapsAtPhrases() const {
  return _impl->wrapsAtPhrases;
}

void PhTextLayerComponent::setJustified(bool justified) {
  if (_impl->isJustified == justified)
    return;
  _impl->isJustified = justified;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("justified");
}
bool PhTextLayerComponent::isJustified() const { return _impl->isJustified; }

void PhTextLayerComponent::setClosesUpPunctuation(bool closes) {
  if (_impl->closesUpPunctuation == closes)
    return;
  _impl->closesUpPunctuation = closes;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("closeUpPunctuation");
}
bool PhTextLayerComponent::closesUpPunctuation() const {
  return _impl->closesUpPunctuation;
}

void PhTextLayerComponent::setHangsPunctuation(bool hangs) {
  if (_impl->hangsPunctuation == hangs)
    return;
  _impl->hangsPunctuation = hangs;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("hangingPunctuation");
}
bool PhTextLayerComponent::hangsPunctuation() const {
  return _impl->hangsPunctuation;
}

void PhTextLayerComponent::setReadsRuby(bool reads) {
  if (_impl->readsRuby == reads)
    return;
  _impl->readsRuby = reads;
  _impl->phrases.reset();
  _impl->read.reset();
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("ruby");
}
bool PhTextLayerComponent::readsRuby() const { return _impl->readsRuby; }

const std::string &PhTextLayerComponent::plainText() const {
  return _impl->shown().text;
}

void PhTextLayerComponent::setVertical(bool vertical) {
  if (_impl->isVertical == vertical)
    return;
  _impl->isVertical = vertical;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("vertical");
}
bool PhTextLayerComponent::isVertical() const { return _impl->isVertical; }

void PhTextLayerComponent::setUprightDigits(int digits) {
  digits = std::clamp(digits, 0, 4);
  if (_impl->uprightDigits == digits)
    return;
  _impl->uprightDigits = digits;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("uprightDigits");
}
int PhTextLayerComponent::uprightDigits() const { return _impl->uprightDigits; }

void PhTextLayerComponent::setOutlineWidth(float width) {
  width = std::max(width, 0.0f);
  if (!std::isfinite(width) || _impl->outline.width == width)
    return;
  _impl->outline.width = width;
  _impl->dirty = true;
  notifyPropertyChanged("outlineWidth");
}
float PhTextLayerComponent::outlineWidth() const {
  return _impl->outline.width;
}
bool PhTextLayerComponent::hasOutline() const { return _impl->hasOutline(); }
float PhTextLayerComponent::shownBeyond() const {
  float beyond = _impl->wholeWidth() * 0.5f;
  for (const Impl::Outline &line : _impl->around)
    beyond = std::max(beyond, line.width * 0.5f + line.offset.norm());
  return beyond;
}

void PhTextLayerComponent::setOutlineFill(Fill fill) {
  if (!_impl->outline.paint->setFill(fill))
    return;
  _impl->dirty = true;
  notifyPropertyChanged("outlineFill");
}
PhTextLayerComponent::Fill PhTextLayerComponent::outlineFill() const {
  return _impl->outline.paint->fill();
}
bool PhTextLayerComponent::hasOutlineGradient() const {
  return _impl->outline.paint->hasGradient();
}
bool PhTextLayerComponent::isOutlineGradientRound() const {
  return _impl->outline.paint->isRound();
}
bool PhTextLayerComponent::hasOutlineGradientEnds() const {
  return _impl->outline.paint->hasEnds();
}
void PhTextLayerComponent::setOutlineGradient(const PhGradient &gradient) {
  if (_impl->outline.paint->setGradient(gradient))
    notifyPropertyChanged("outlineGradient");
}
PhGradient PhTextLayerComponent::outlineGradient() const {
  return _impl->outline.paint->gradient();
}
void PhTextLayerComponent::setOutlineGradientStart(const PhVector2f &at) {
  if (_impl->outline.paint->setStart(at))
    notifyPropertyChanged("outlineGradientStart");
}
PhVector2f PhTextLayerComponent::outlineGradientStart() const {
  return _impl->outline.paint->start();
}
void PhTextLayerComponent::setOutlineGradientEnd(const PhVector2f &at) {
  if (_impl->outline.paint->setEnd(at))
    notifyPropertyChanged("outlineGradientEnd");
}
PhVector2f PhTextLayerComponent::outlineGradientEnd() const {
  return _impl->outline.paint->end();
}
void PhTextLayerComponent::setOutlineGradientFocus(const PhVector2f &at) {
  if (_impl->outline.paint->setFocus(at))
    notifyPropertyChanged("outlineGradientFocus");
}
PhVector2f PhTextLayerComponent::outlineGradientFocus() const {
  return _impl->outline.paint->focus();
}
void PhTextLayerComponent::setOutlineGradientAspect(float aspect) {
  if (_impl->outline.paint->setAspect(aspect))
    notifyPropertyChanged("outlineGradientAspect");
}
float PhTextLayerComponent::outlineGradientAspect() const {
  return _impl->outline.paint->aspect();
}
void PhTextLayerComponent::setOutlineGradientSpread(Spread spread) {
  if (_impl->outline.paint->setSpread(spread))
    notifyPropertyChanged("outlineGradientSpread");
}
PhTextLayerComponent::Spread
PhTextLayerComponent::outlineGradientSpread() const {
  return _impl->outline.paint->spread();
}
void PhTextLayerComponent::setOutlineGradientOffset(float offset) {
  if (_impl->outline.paint->setOffset(offset))
    notifyPropertyChanged("outlineGradientOffset");
}
void PhTextLayerComponent::setOutlineGradientOver(GradientOver over) {
  if (_impl->outline.over == over)
    return;
  _impl->outline.over = over;
  _impl->dirty = true;
  notifyPropertyChanged("outlineGradientOver");
}
PhTextLayerComponent::GradientOver
PhTextLayerComponent::outlineGradientOver() const {
  return _impl->outline.over;
}
float PhTextLayerComponent::outlineGradientOffset() const {
  return _impl->outline.paint->offset();
}

void PhTextLayerComponent::setOutlineColor(const PhColor &color) {
  if (_impl->outline.solid.color == color)
    return;
  _impl->outline.solid.color = color;
  if (!_impl->animators.empty())
    _impl->dirty = true;
  notifyPropertyChanged("outlineColor");
}
PhColor PhTextLayerComponent::outlineColor() const {
  return _impl->outline.solid.color;
}

void PhTextLayerComponent::setOutlineJoin(Join join) {
  if (_impl->outline.join == join)
    return;
  _impl->outline.join = join;
  _impl->dirty = true;
  notifyPropertyChanged("outlineJoin");
}
PhTextLayerComponent::Join PhTextLayerComponent::outlineJoin() const {
  return _impl->outline.join;
}

void PhTextLayerComponent::setOutlineBehind(bool behind) {
  if (_impl->outlineBehind == behind)
    return;
  _impl->outlineBehind = behind;
  notifyPropertyChanged("outlineBehind");
}
bool PhTextLayerComponent::outlineBehind() const {
  return _impl->outlineBehind;
}

PhVector2f PhTextLayerComponent::contentSize() const {
  return _impl->contentSize;
}

PhVector2f PhTextLayerComponent::beginning() const {
  const PhTextLayout &layout = _impl->layout;
  const PhVector2f &size = _impl->contentSize;
  const float middle = layout.firstMiddle * static_cast<float>(_impl->fontSize);
  const float part = partBefore(_impl->align);
  if (layout.isVertical)
    return {middle, size.y() * (1.0f - part)};
  const float top = layout.top * static_cast<float>(_impl->fontSize);
  return {size.x() * part, size.y() - top + middle};
}

void PhTextLayerComponent::setFont(PhRef<PhFontResource> font) {
  if (_impl->font.shared() == font.shared())
    return;
  _impl->font = font.shared();
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("font");
}
PhRef<PhFontResource> PhTextLayerComponent::font() const {
  return _impl->font.shared();
}
void PhTextLayerComponent::setFallbackFont(PhRef<PhFontResource> font) {
  if (_impl->fallbackFont.shared() == font.shared())
    return;
  _impl->fallbackFont = font.shared();
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("fallbackFont");
}
PhRef<PhFontResource> PhTextLayerComponent::fallbackFont() const {
  return _impl->fallbackFont.shared();
}
void PhTextLayerComponent::setFallbackSize(float size) {
  if (!std::isfinite(size))
    return;
  size = std::clamp(size, kPhLeastFallbackSize, kPhMostFallbackSize);
  if (_impl->fallbackSize == size)
    return;
  _impl->fallbackSize = size;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("fallbackSize");
}
float PhTextLayerComponent::fallbackSize() const { return _impl->fallbackSize; }
void PhTextLayerComponent::setFallbackOffset(float offset) {
  if (!std::isfinite(offset) || _impl->fallbackOffset == offset)
    return;
  _impl->fallbackOffset = offset;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("fallbackOffset");
}
float PhTextLayerComponent::fallbackOffset() const {
  return _impl->fallbackOffset;
}

bool PhTextLayerComponent::updateLayout() {
  if (!_impl->layoutDirty)
    return true;
  if (!_impl->font && _impl->text.empty())
    return false;
  for (const PhRef<PhFontResource> &font : {_impl->font, _impl->fallbackFont})
    if (font)
      font->load();
  PhFontChoice choice = _impl->choice();
  auto face = choice.face;
  if (!face || !face->isReady())
    return false;
  PhTextSettings settings;
  settings.setFallback(choice);
  settings.align = _impl->align;
  settings.lineSpacing = _impl->lineSpacing;
  settings.letterSpacing = _impl->letterSpacing;
  if (_impl->wraps())
    settings.wrapLength =
        _impl->wrapLength / static_cast<float>(_impl->fontSize);
  settings.isVertical = _impl->isVertical && !_impl->path;
  settings.uprightDigits = _impl->uprightDigits;
  settings.isJustified = _impl->isJustified;
  settings.closesUp = _impl->closesUpPunctuation;
  settings.hangs = _impl->hangsPunctuation;
  const PhRubyText &text = _impl->shown();
  settings.rubies = text.rubies;
  const PhLayer *on = layer();
  const auto *counter =
      on ? on->getEnabledComponent<PhTextCounterLayerComponent>() : nullptr;
  settings.evenDigits = counter && counter->evenDigits();
  _impl->counted.reset();
  _impl->fontsRevision = PhFontSystem::revision();
  std::vector<uint32_t> phrases;
  const bool wrapsAtPhrases = _impl->wraps() && _impl->wrapsAtPhrases;
  if (wrapsAtPhrases)
    settings.phrases = phrases = _impl->shownPhrases();
  _impl->layout = phLayoutText(*face, text.text, settings);
  _impl->measureParts();
  _impl->lineCount = 0;
  int line = -1;
  for (const PhPositionedGlyph &glyph : _impl->layout.glyphs)
    if (std::exchange(line, glyph.line) != glyph.line)
      ++_impl->lineCount;
  if (counter && counter->progress() != 1.0f) {
    const std::vector<char32_t> points = phDecodeUtf8(text.text);
    _impl->counted = counter->counted({points.data(), points.size()});
    if (wrapsAtPhrases)
      settings.phrases = phrases = _impl->shownPhrases();
    // One of a part of a number has nothing to be over.
    std::vector<PhRuby> rubies;
    for (PhRuby ruby : text.rubies) {
      const uint32_t ends[] = {ruby.from, ruby.from + ruby.count};
      const std::vector<uint32_t> now = _impl->counted->moved(ends);
      if (now.size() == 2 && now[0] < now[1]) {
        ruby.from = now[0];
        ruby.count = now[1] - now[0];
        rubies.push_back(std::move(ruby));
      }
    }
    // Lines stay as far apart as they are.
    if (rubies.empty() && !text.rubies.empty())
      rubies.emplace_back();
    settings.rubies = rubies;
    showCounted(*face, settings);
  }
  const float capital = face->glyphMetrics(U'H').bearingY;
  _impl->capHeight = capital > 0.0f ? capital : face->metrics().ascent;
  _impl->laidOutWith = std::move(face);
  _impl->laidOutAs = std::move(choice);
  _impl->layoutDirty = false;
  updateContentSize();
  syncLayerSize();
  return true;
}

void PhTextLayerComponent::showCounted(const PhFontFace &face,
                                       const PhTextSettings &settings) {
  PhTextLayout shown =
      phLayoutText(face, phFromCodePoints(_impl->counted->text), settings);
  // What does not change stays where it is, on the side it is aligned to.
  const float wider = _impl->layout.width - shown.width;
  const float higher = _impl->layout.height - shown.height;
  const float part = partBefore(settings.align);
  for (PhPositionedGlyph &glyph : shown.glyphs) {
    if (!shown.isVertical) {
      glyph.x += wider * part;
      glyph.along += wider * part;
      continue;
    }
    glyph.x += wider;
    glyph.baseline += wider;
    glyph.y -= higher * part;
    glyph.along += higher * part;
  }
  shown.firstMiddle = _impl->layout.firstMiddle;
  shown.width = _impl->layout.width;
  shown.height = _impl->layout.height;
  _impl->layout = std::move(shown);
}

void PhTextLayerComponent::updateContentSize() {
  const float fontSize = static_cast<float>(_impl->fontSize);
  _impl->contentSize = {
      std::max(0.0f, _impl->layout.width * fontSize),
      std::max(0.0f, _impl->layout.height * fontSize),
  };
}

void PhTextLayerComponent::syncLayerSize() {
  auto *node = layer();
  if (!node)
    return;
  _impl->syncingLayerSize = true;
  node->setSize({std::max(1.0f, _impl->contentSize.x()),
                 std::max(1.0f, _impl->contentSize.y())});
  _impl->syncingLayerSize = false;
}

void PhTextLayerComponent::syncTextToLayer() {
  auto *node = layer();
  if (!node || _impl->layout.glyphs.empty())
    return;

  if (_impl->wraps()) {
    const bool isVertical = _impl->layout.isVertical;
    const float length = isVertical ? node->size().y() : node->size().x();
    const float was =
        isVertical ? _impl->contentSize.y() : _impl->contentSize.x();
    if (std::abs(length - was) > 1e-3f)
      setWrapLength(std::max(length, 1.0f));
    // As high as it then is, whatever was asked for.
    syncLayerSize();
    return;
  }

  // Largest fontSize whose content fits the node box, aspect-locked.
  float fitted = std::numeric_limits<float>::max();
  if (_impl->layout.width > 1e-6f)
    fitted = std::min(fitted, node->size().x() / _impl->layout.width);
  if (_impl->layout.height > 1e-6f)
    fitted = std::min(fitted, node->size().y() / _impl->layout.height);
  if (!std::isfinite(fitted))
    return;

  const int fontSize =
      std::max(1, static_cast<int>(std::floor(fitted + 1e-4f)));
  if (_impl->fontSize != fontSize) {
    _impl->fontSize = fontSize;
    _impl->dirty = true;
    updateContentSize();
    notifyPropertyChanged("fontSize");
  }
  // Snap the box back to the aspect-locked content size (required so
  // node.size == contentSize keeps the normalized geometry correct).
  syncLayerSize();
}

void PhTextLayerComponent::rebuild() {
  const auto empty = [&](PhShape2d &shape) {
    shape.vertices.clear();
    shape.indices.clear();
    shape.layout = PhVertexLayout2d::Pos;
    shape.revision = ++_impl->revision;
  };
  empty(_impl->shape);
  const auto begin = [&](Impl::Outline &line) {
    empty(line.shape);
    line.gradient = nullptr;
    line.isVaried = line.isFaint = false;
  };
  begin(_impl->outline);
  for (Impl::Outline &line : _impl->around)
    begin(line);
  _impl->parts.clear();
  _impl->frame.reset();
  _impl->dirty = false;

  if (!updateLayout() || _impl->text.empty() || _impl->layout.glyphs.empty())
    return;

  const float cw = _impl->contentSize.x();
  const float ch = _impl->contentSize.y();
  if (cw <= 0.0f || ch <= 0.0f)
    return;

  const PhFontFace &font = *_impl->laidOutWith;
  const PhTextLayout &layout = _impl->layout;
  const float fs = static_cast<float>(_impl->fontSize);
  const bool hasLine = _impl->hasOutline();
  const bool hasGradient = _impl->paint.hasGradient();
  // Normalize pixel-space glyph coords to the node [0,1] frame so the generic
  // renderer's getRenderMatrix (node.size == contentSize) reproduces the exact
  // pixel placement (pivot cancels; fontSize cancels — geometry is scale-free).
  // `places` takes a glyph's outline to pixels.
  Impl::Parts parts(*_impl);
  const auto inLayer = [&](const PhVectorTransform &places) {
    return _impl->inLayer(places);
  };
  const auto put = [&](PhShape2d &shape, const PhGlyphMesh &mesh,
                       const PhPositionedGlyph &glyph,
                       const PhVectorTransform &places, const Ink &ink,
                       const Impl::Outline *line = nullptr) {
    if (mesh.vertices.empty())
      return;
    PhVectorTransform m = inLayer(places), home = _impl->home(glyph);
    // An extrusion has the way it goes in its mesh.
    if (line && line->style != Style::Extrusion) {
      const PhVector2f by = _impl->offsetOf(*line, glyph, places);
      m[4] += by.x() / cw;
      m[5] += by.y() / ch;
      home[4] += line->offset.x() / cw;
      home[5] += line->offset.y() / ch;
    }
    auto &verts = shape.vertices;
    auto &indices = shape.indices;
    const bool mixed = shape.layout == PhVertexLayout2d::PosUVMix;
    if (mixed)
      home = parts.in(line && line->gradient ? *line->gradient : _impl->paint,
                      home, static_cast<size_t>(&glyph - layout.glyphs.data()));
    const bool coloured = mixed || shape.layout == PhVertexLayout2d::PosPaint;
    const size_t from = verts.size();
    const size_t stride = shape.floatsPerVertex();
    const uint32_t base = static_cast<uint32_t>(from / stride);
    verts.resize(from + mesh.vertices.size() * stride);
    float *to = verts.data() + from;
    for (const PhVector2f &v : mesh.vertices) {
      const float x = v.x(), y = v.y();
      *to++ = m[0] * x + m[2] * y + m[4];
      *to++ = m[1] * x + m[3] * y + m[5];
      if (mixed) {
        const PhVector2f written = PhVectorTransforms::moved(home, v);
        *to++ = written.x();
        *to++ = written.y();
        *to++ = ink.kept;
        *to++ = ink.keptOpacity;
      }
      if (coloured) {
        *to++ = ink.color.r;
        *to++ = ink.color.g;
        *to++ = ink.color.b;
        *to++ = ink.color.a;
      }
    }
    const size_t first = indices.size();
    indices.resize(first + mesh.indices.size());
    for (size_t i = 0; i < mesh.indices.size(); ++i)
      indices[first + i] = base + mesh.indices[i];
  };

  if (hasGradient)
    _impl->shape.layout = PhVertexLayout2d::PosUVMix;
  std::vector<Impl::Outline *> outlines;
  if (hasLine)
    outlines.push_back(&_impl->outline);
  for (Impl::Outline &line : _impl->around)
    outlines.push_back(&line);
  for (Impl::Outline *line : outlines) {
    if (line->paint->hasGradient()) {
      line->shape.layout = PhVertexLayout2d::PosUVMix;
      line->gradient = line->paint.get();
    }
    _impl->makeLines(*line, line->width);
  }
  const auto extrude = [&](const auto &placedOf) {
    for (Impl::Outline *line : outlines) {
      if (line->style != Style::Extrusion)
        continue;
      std::vector<Impl::Placed> placed;
      placed.reserve(layout.glyphs.size());
      for (size_t i = 0; i < layout.glyphs.size(); ++i)
        placed.push_back(placedOf(*line, i));
      _impl->extrude(*line, placed);
    }
  };
  // Letters that do not look alike where they lie over one another.
  const auto isOverParts = [&](const Impl::Outline &line) {
    return line.gradient && _impl->overOf(*line.gradient) != GradientOver::Text;
  };
  // What there is of a line for one of the letters.
  const auto meshOf = [&](const Impl::Outline &line,
                          size_t i) -> const PhGlyphMesh * {
    if (line.style != Style::Extrusion)
      return &line.lines.of.at(_impl->keyOf(layout.glyphs[i]));
    const auto &made = line.lines.swept[i].mesh;
    return made ? &*made : nullptr;
  };
  if (_impl->animators.empty() && !_impl->path && !_impl->counted) {
    const Ink all{PhColor(0.0f, 0.0f, 0.0f, 0.0f), 1.0f, 1.0f};
    const auto placesOf = [&](const PhPositionedGlyph &pg) {
      const auto &[a, b, c, d] = pg.shape;
      return PhVectorTransform{a * fs, b * fs,    c * fs,
                               d * fs, pg.x * fs, pg.y * fs};
    };
    extrude([&](const Impl::Outline &, size_t i) {
      return Impl::Placed{placesOf(layout.glyphs[i]), {}};
    });
    for (size_t i = 0; i < layout.glyphs.size(); ++i) {
      const PhPositionedGlyph &pg = layout.glyphs[i];
      const PhVectorTransform places = placesOf(pg);
      if (fill() != Fill::None)
        put(_impl->shape, _impl->faceOf(pg).glyphMesh(pg.glyph), pg, places,
            all);
    }
    for (Impl::Outline *line : outlines) {
      // As below: the last one is there.
      line->isVaried = isOverParts(*line);
      for (size_t k = 0; k < layout.glyphs.size(); ++k) {
        const size_t i = line->isVaried ? layout.glyphs.size() - 1 - k : k;
        if (const PhGlyphMesh *mesh = meshOf(*line, i))
          put(line->shape, *mesh, layout.glyphs[i], placesOf(layout.glyphs[i]),
              all, line);
      }
    }
    return;
  }
  auto letters = _impl->arrange(
      _impl->animators, layer() ? layer()->pivot() : PhVector2f(0.0f, 0.0f));
  std::vector<Ink> insides;
  insides.reserve(letters.size());
  for (const auto &letter : letters)
    insides.push_back(_impl->inkOf(letter));
  // Those of which only a part is drawn are without what is inside, and in a
  // text with no outline have a line of their own until that is there.
  const auto unfinished = std::ranges::find_if(
      letters, [](const auto &letter) { return letter.drawn < 1.0f; });
  const bool isUnfinished = unfinished != letters.end();
  struct Line {
    Impl::Outline *of;
    float width;
    std::vector<Ink> inks;
    std::unordered_map<size_t, PhGlyphMesh> begun;
  };
  std::vector<Line> lines;
  if (isUnfinished && !hasLine) {
    Impl::Outline &own = _impl->outline;
    const float width = unfinished->drawnWidth > 0.0f
                            ? unfinished->drawnWidth
                            : std::max(fs / 40.0f, 1.0f);
    _impl->makeLines(own, width, letters);
    own.shape.layout =
        hasGradient ? PhVertexLayout2d::PosUVMix : PhVertexLayout2d::PosPaint;
    own.gradient = hasGradient ? &_impl->paint : nullptr;
    lines.push_back({&own, width, {}, {}});
  }
  for (Impl::Outline *line : outlines)
    lines.push_back({line, line->width, {}, {}});
  constexpr float kOutlined = PhTextAnimatorLayerComponent::kOutlined;
  const auto insideOf = [&](const auto &letter) {
    return std::clamp((letter.drawn - kOutlined) / (1.0f - kOutlined), 0.0f,
                      1.0f);
  };
  for (Line &line : lines) {
    line.inks.reserve(letters.size());
    for (size_t i = 0; i < letters.size(); ++i) {
      const bool isOfInside = !hasLine && !line.of->by;
      const float inside = insideOf(letters[i]);
      const Ink ink = isOfInside ? insides[i].faded(1.0f - inside * inside)
                                 : _impl->inkOf(*line.of, letters[i]);
      // A body has no part to be drawn, and is there with what is inside.
      line.inks.push_back(line.of->style != Style::Line ? ink.faded(inside)
                          : letters[i].drawn > 0.0f     ? ink
                                                        : ink.faded(0.0f));
    }
    if (isUnfinished && line.of->style == Style::Line)
      line.begun = _impl->makeParts(letters, line.width, line.of->join);
  }
  for (size_t i = 0; i < letters.size(); ++i)
    if (letters[i].drawn < 1.0f)
      insides[i] = insides[i].faded(insideOf(letters[i]));
  // Those with colours of their own have them in the shape.
  const auto isAnyOther = [](const std::vector<Ink> &inks,
                             const PhColor &color) {
    return std::ranges::any_of(
        inks, [&](const Ink &ink) { return ink.color != color; });
  };
  if (!hasGradient && isAnyOther(insides, color()))
    _impl->shape.layout = PhVertexLayout2d::PosPaint;
  for (const Line &line : lines)
    if (line.of->shape.layout == PhVertexLayout2d::Pos &&
        isAnyOther(line.inks, line.of->solid.color))
      line.of->shape.layout = PhVertexLayout2d::PosPaint;
  extrude([&](const Impl::Outline &of, size_t i) {
    const auto line = std::ranges::find(lines, &of, &Line::of);
    return Impl::Placed{letters[i].places, letters[i].windows,
                        of.shape.layout == PhVertexLayout2d::Pos ||
                            line->inks[i].isSeen()};
  });
  // Letters that only come and go are looked for where they belong as well, and
  // a number is where it will be.
  if (!_impl->path)
    _impl->parts.push_back(PhVectorTransforms::kIdentity);
  const auto isPlaced = [&](size_t i) {
    return std::ranges::all_of(letters[i].places,
                               [](float m) { return std::isfinite(m); });
  };
  const auto putSeen = [&](size_t i, PhShape2d &shape, const PhGlyphMesh &mesh,
                           const Ink &with,
                           const Impl::Outline *line = nullptr) {
    const PhPositionedGlyph &glyph = layout.glyphs[i];
    const auto &places = letters[i].places;
    if (line && line->style == Style::Extrusion) {
      put(shape, mesh, glyph, places, with, line);
      return;
    }
    std::optional<PhGlyphMesh> rest;
    for (const PhVectorTransform &window : letters[i].windows) {
      const auto back = PhVectorTransforms::inverted(window);
      if (!back)
        return;
      if (auto less = within(rest ? *rest : mesh,
                             PhVectorTransforms::joined(places, *back)))
        rest = std::move(less);
    }
    put(shape, rest ? *rest : mesh, glyph, places, with, line);
  };
  // Where letters that look alike lie over one another it is the same which of
  // them is there. Of others the most opaque one is, or else the last, and so
  // it comes first (Overlay::Overlaps::First).
  const auto inOrder = [&](Impl::Outline &line, const std::vector<Ink> &inks) {
    line.isVaried = isOverParts(line);
    std::vector<size_t> order(inks.size());
    std::iota(order.begin(), order.end(), size_t{0});
    const Ink *first = nullptr;
    for (const Ink &ink : inks) {
      if (!ink.isSeen())
        continue;
      first = first ? first : &ink;
      line.isVaried = line.isVaried || ink != *first;
      line.isFaint = line.isFaint || ink.opacity() < 1.0f;
    }
    if (line.isVaried)
      std::ranges::sort(order, [&](size_t a, size_t b) {
        return std::pair(inks[a].opacity(), a) >
               std::pair(inks[b].opacity(), b);
      });
    return order;
  };
  const float descent = font.metrics().descent;
  for (size_t i = 0; i < letters.size(); ++i) {
    const auto &places = letters[i].places;
    if (!isPlaced(i))
      continue;
    const PhPositionedGlyph &glyph = layout.glyphs[i];
    if (!layout.isVertical) {
      // In the units of the glyph, whose places make it as large as it is.
      const float unit = 1.0f / layout.sizeOf(glyph);
      _impl->parts.push_back(inLayer(PhVectorTransforms::joined(
          {glyph.advance * unit, 0.0f, 0.0f,
           (font.metrics().ascent - descent) * unit, 0.0f, descent * unit},
          places)));
    } else if (const auto &[a, b, c, d] = glyph.shape;
               const auto back = PhVectorTransforms::inverted(
                   {a, b, c, d, glyph.x, glyph.y})) {
      // Its part of the line, which is not how the glyph lies in it.
      _impl->parts.push_back(inLayer(PhVectorTransforms::joined(
          PhVectorTransforms::joined({1.0f, 0.0f, 0.0f, glyph.advance,
                                      glyph.baseline - 0.5f,
                                      -glyph.along - glyph.advance},
                                     *back),
          places)));
    }
    if (_impl->shape.layout == PhVertexLayout2d::Pos || insides[i].isSeen())
      putSeen(i, _impl->shape, _impl->faceOf(glyph).glyphMesh(glyph.glyph),
              insides[i]);
  }
  for (const Line &line : lines) {
    PhShape2d &shape = line.of->shape;
    for (const size_t i : inOrder(*line.of, line.inks)) {
      if (!isPlaced(i) ||
          (shape.layout != PhVertexLayout2d::Pos && !line.inks[i].isSeen()))
        continue;
      const auto part = line.begun.find(i);
      if (const PhGlyphMesh *mesh =
              part != line.begun.end() ? &part->second : meshOf(*line.of, i))
        putSeen(i, shape, *mesh, line.inks[i], line.of);
    }
  }
  if (!_impl->path || _impl->parts.empty())
    return;
  PhRectf around(PhVectorTransforms::moved(_impl->parts[0], {0.0f, 0.0f}),
                 {0.0f, 0.0f});
  for (const PhVectorTransform &part : _impl->parts)
    for (const float x : {0.0f, 1.0f})
      for (const float y : {0.0f, 1.0f})
        around.expand(PhVectorTransforms::moved(part, {x, y}));
  _impl->frame = PhLayerFrame{around, {}};
}

PhVectorDocument PhTextLayerComponent::drawing(bool asWritten) {
  using Node = PhVectorDocument::Node;
  using namespace PhVectorTransforms;
  onUpdateContent();
  PhVectorDocument made;
  made.size = _impl->contentSize;
  const PhTextLayout &layout = _impl->layout;
  if (!layer() || _impl->layoutDirty || layout.glyphs.empty() ||
      !(made.size.x() > 0.0f) || !(made.size.y() > 0.0f))
    return made;
  const float size = static_cast<float>(_impl->fontSize);
  // Down from the upper side.
  const PhVectorTransform toPage{1.0f,  0.0f, 0.0f,
                                 -1.0f, 0.0f, layout.top * size};
  std::span<const PhTextAnimatorLayerComponent *const> by = _impl->animators;
  if (asWritten)
    by = {};
  const auto letters = _impl->arrange(by, layer()->pivot());
  Impl::Parts parts(*_impl);
  const auto paintOf = [&](const PhShapePaint &of, const Ink &ink,
                           const PhPositionedGlyph &glyph,
                           const PhVector2f &aside = {0.0f, 0.0f}) {
    PhVectorDocument::Paint paint;
    paint.color = ink.color;
    if (!of.hasGradient())
      return paint;
    paint = of.material.paint;
    PhVectorTransform home = _impl->home(glyph);
    home[4] += aside.x() / made.size.x();
    home[5] += aside.y() / made.size.y();
    home =
        parts.in(of, home, static_cast<size_t>(&glyph - layout.glyphs.data()));
    paint.toGradient = joined(home, paint.toGradient);
    for (auto &[at, color] : paint.stops)
      color = {color.r * ink.kept + ink.color.r,
               color.g * ink.kept + ink.color.g,
               color.b * ink.kept + ink.color.b,
               color.a * ink.keptOpacity + ink.color.a};
    return paint;
  };

  std::unordered_map<uint64_t, PhVectorPath> paths;
  Node lines, fills;
  lines.name = "Lines";
  std::vector<Node> around(_impl->around.size(), lines);
  for (size_t k = 0; k < around.size(); ++k)
    if (_impl->around[k].style != Style::Line)
      around[k].name =
          _impl->around[k].style == Style::Shadow ? "Shadow" : "Extrusion";
  std::vector<std::unordered_map<uint64_t, PhVectorPath>> bodies(around.size());
  for (size_t i = 0; i < letters.size(); ++i) {
    const auto &letter = letters[i];
    const PhPositionedGlyph &glyph = layout.glyphs[i];
    if (!(letter.drawn > 0.0f) ||
        !std::ranges::all_of(letter.places,
                             [](float m) { return std::isfinite(m); }))
      continue;
    const auto back = inverted(letter.places);
    const PhFontFace &face = _impl->faceOf(glyph);
    const auto [path, isNew] = paths.try_emplace(face.keyOf(glyph.glyph));
    if (isNew)
      path->second = outlineOf(face, glyph.glyph);
    if (!back || path->second.steps.empty())
      continue;
    Node node;
    node.name = phFromCodePoints(std::u32string_view(&glyph.codepoint, 1));
    node.transform = joined(letter.places, toPage);
    node.path = path->second;
    bool isSeen = true;
    // With the lines around it, which may be cut where the letter is not.
    PhGlyphMesh whole = face.glyphMesh(glyph.glyph);
    if (const float wide = _impl->wholeWidth(); wide > 0.0f)
      whole = boxAround(whole, wide * 0.5f / (size * layout.sizeOf(glyph)));
    for (const PhVectorTransform &window : letter.windows) {
      const auto toWindow = inverted(window);
      isSeen = isSeen && toWindow;
      if (!toWindow)
        break;
      // Only where it cuts anything off.
      const auto rest = within(whole, joined(letter.places, *toWindow));
      if (!rest)
        continue;
      isSeen = isSeen && !rest->indices.empty();
      auto clip = std::make_shared<PhVectorDocument::Clip>();
      clip->parts.push_back({.path = PhVectorPath::rect(0.0f, 0.0f, 1.0f, 1.0f),
                             .transform = joined(window, *back)});
      clip->also = std::move(node.clip);
      node.clip = std::move(clip);
    }
    if (!isSeen)
      continue;
    const Ink ink = _impl->inkOf(letter);
    const bool isFilled = ink.isSeen();
    const auto inkOfLine = [&](const Impl::Outline &line) {
      return _impl->inkOf(line, letter);
    };
    const bool hasLine = hasOutline() && inkOfLine(_impl->outline).isSeen();
    const auto drawLine = [&](Node &on, const Impl::Outline &line) {
      on.stroke = paintOf(*line.paint, inkOfLine(line), glyph);
      on.pen.width = line.width / (size * layout.sizeOf(glyph));
      on.pen.join = line.join;
    };
    for (size_t k = 0; k < around.size(); ++k) {
      const Impl::Outline &line = _impl->around[k];
      if (!inkOfLine(line).isSeen())
        continue;
      Node on = node;
      if (line.style == Style::Extrusion) {
        auto sweep = _impl->sweepOf(line, glyph, letter.places, letter.windows);
        if (!sweep)
          continue;
        on.path = pathOf(
            PhOutlines::enclosed(swept(std::move(sweep->rings), sweep->by)));
        on.clip = nullptr;
        on.fill = paintOf(*line.paint, inkOfLine(line), glyph);
      } else {
        const PhVector2f by = _impl->offsetOf(line, glyph, letter.places);
        PhVectorTransform places = letter.places;
        places[4] += by.x();
        places[5] += by.y();
        on.transform = joined(places, toPage);
        const PhShapePaint &paint = *line.paint;
        if (line.style == Style::Line) {
          drawLine(on, line);
          on.stroke = paintOf(paint, inkOfLine(line), glyph, line.offset);
        } else {
          on.fill = paintOf(paint, inkOfLine(line), glyph, line.offset);
          if (line.width > 0.0f) {
            const auto [body, isFirst] =
                bodies[k].try_emplace(face.keyOf(glyph.glyph));
            if (isFirst)
              body->second = pathOf(bodyOf(
                  face.glyphContours(glyph.glyph),
                  line.width / (size * layout.sizeOf(glyph)), line.join));
            on.path = body->second;
          }
        }
      }
      around[k].children.push_back(std::move(on));
    }
    if (hasLine && (_impl->outlineBehind || !isFilled))
      drawLine(lines.children.emplace_back(node), _impl->outline);
    if (!isFilled)
      continue;
    node.fill = paintOf(_impl->paint, ink, glyph);
    if (hasLine && !_impl->outlineBehind)
      drawLine(node, _impl->outline);
    fills.children.push_back(std::move(node));
  }
  std::ranges::reverse(around);
  around.push_back(std::move(lines));
  for (Node &each : around) {
    fadeAsOne(each);
    if (!each.children.empty())
      made.root.children.push_back(std::move(each));
  }
  std::ranges::move(fills.children, std::back_inserter(made.root.children));
  return made;
}

int PhTextLayerComponent::lineCount() const {
  return _impl->laidOutWith
             ? _impl->lineCount
             : PhTextAnimatorLayerComponent::countOf(
                   plainText(), PhTextAnimatorLayerComponent::Unit::Lines);
}

bool PhTextLayerComponent::usesPhrases() const {
  if (_impl->wraps() && _impl->wrapsAtPhrases)
    return true;
  const PhLayer *on = layer();
  return on && std::ranges::any_of(on->allComponents(), [](auto *component) {
           const auto *animator =
               dynamic_cast<PhTextAnimatorLayerComponent *>(component);
           return animator && animator->unit() ==
                                  PhTextAnimatorLayerComponent::Unit::Phrases;
         });
}

const PhShape2d *PhTextLayerComponent::shape() const { return &_impl->shape; }
std::vector<PhVectorTransform> PhTextLayerComponent::shownParts() const {
  return _impl->parts;
}
std::optional<PhLayerFrame> PhTextLayerComponent::shownFrame() const {
  return _impl->frame;
}
PhMaterial2d *PhTextLayerComponent::material() const {
  if (_impl->shape.layout == PhVertexLayout2d::PosUVMix)
    return &_impl->paint.material;
  if (_impl->shape.layout == PhVertexLayout2d::PosPaint)
    return &_impl->letterMaterial;
  return &_impl->material;
}

std::span<const PhShapeProvider2d::Overlay>
PhTextLayerComponent::overlays() const {
  std::vector<Overlay> &all = _impl->overlays;
  all.clear();
  const auto add = [&](const Impl::Outline &line, bool under) {
    if (line.shape.empty())
      return;
    const PhMaterial2d *material = &line.solid;
    if (line.shape.layout == PhVertexLayout2d::PosPaint)
      material = &_impl->letterMaterial;
    else if (line.gradient)
      material = &line.gradient->material;
    all.push_back({&line.shape, material, under, line.overlaps()});
  };
  for (size_t i = _impl->around.size(); i-- > 0;)
    add(_impl->around[i], true);
  add(_impl->outline, _impl->outlineBehind);
  return all;
}

void PhTextLayerComponent::onUpdateContent() {
  _impl->animators.clear();
  std::vector<uint64_t> arranged;
  std::vector<const PhTextOutlineLayerComponent *> outlines;
  const auto *pathBefore = std::exchange(_impl->path, nullptr);
  uint64_t counted = 0;
  if (const PhLayer *on = layer())
    for (auto *component : on->allComponents()) {
      if (!component || !component->isEnabled())
        continue;
      if (auto *animator =
              dynamic_cast<PhTextAnimatorLayerComponent *>(component)) {
        animator->lookAround();
        _impl->animators.push_back(animator);
        arranged.push_back(animator->revision());
      } else if (auto *path =
                     dynamic_cast<PhTextPathLayerComponent *>(component)) {
        path->lookAround();
        if (path->leads() && !_impl->path)
          _impl->path = path;
        arranged.push_back(path->revision());
      } else if (auto *counter =
                     dynamic_cast<PhTextCounterLayerComponent *>(component);
                 counter && counted == 0) {
        counter->lookAround();
        counted = counter->revision();
      } else if (auto *outline =
                     dynamic_cast<PhTextOutlineLayerComponent *>(component);
                 outline && outline->isSeen()) {
        outlines.push_back(outline);
      }
    }
  _impl->surround(outlines);
  if (counted != _impl->countedRevision) {
    _impl->countedRevision = counted;
    _impl->layoutDirty = true;
    _impl->dirty = true;
  }
  if (arranged != _impl->arranged) {
    _impl->arranged = std::move(arranged);
    _impl->dirty = true;
  }
  if (!pathBefore != !_impl->path &&
      (_impl->wrapLength > 0.0f || _impl->isVertical)) {
    _impl->layoutDirty = true;
    _impl->dirty = true;
  }
  if (_impl->laidOutWith &&
      (_impl->choice() != _impl->laidOutAs ||
       _impl->fontsRevision != PhFontSystem::revision())) {
    _impl->layoutDirty = true;
    _impl->dirty = true;
  }
  if (_impl->layoutDirty)
    updateLayout();
  if (_impl->dirty)
    rebuild();
  _impl->updatePaint(_impl->paint);
  _impl->updatePaint(*_impl->outline.paint);
  for (const Impl::Outline &line : _impl->around)
    _impl->updatePaint(*line.paint);
  if (_impl->frame && _impl->path)
    _impl->frame->carrierId = _impl->path->carrierId();
}

void PhTextLayerComponent::onMadeNew() {
  // Something to see, of a size for a title.
  setFontSize(96);
  setText("Text");
}

void PhTextLayerComponent::onLoad() {
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
}

PH_REGISTRATION {
  using Fill = PhTextLayerComponent::Fill;
  using GradientOver = PhTextLayerComponent::GradientOver;
  PhType<PhTextLayerComponent> type("TextLayerComponent");
  type.module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Text")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .typeMeta(
          PhMeta::ExclusiveRoles,
          phExclusiveRoles(PhShapeProvider2d::Role, PhMaterialProvider2d::Role))
      .beginEnum<PhTextAlign>("TextAlign")
      .value("Left", PhTextAlign::Left)
      .value("Center", PhTextAlign::Center)
      .value("Right", PhTextAlign::Right)
      .endEnum()
      .beginEnum<GradientOver>("TextGradientOver")
      .value("Text", GradientOver::Text)
      .value("Lines", GradientOver::Lines)
      .value("Letters", GradientOver::Letters)
      .endEnum()
      .property("text", &PhTextLayerComponent::text,
                &PhTextLayerComponent::setText)
      .meta(PhMeta::Widget, "phrases")
      .meta(PhMeta::WidgetSource, "usesPhrases")
      .readOnlyProperty("usesPhrases", &PhTextLayerComponent::usesPhrases)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      // Stored as a resource reference (id), resolved on load.
      .property("font", &PhTextLayerComponent::font,
                &PhTextLayerComponent::setFont)
      .meta(PhMeta::Description,
            "None is one of the machine's own, which may be another on another "
            "machine.")
      .property("fallbackFont", &PhTextLayerComponent::fallbackFont,
                &PhTextLayerComponent::setFallbackFont)
      .meta(PhMeta::Description,
            "For the letters the font lacks, as Japanese ones beside a Latin "
            "font. None is one of the machine's own that goes with it.")
      .property("fallbackSize", &PhTextLayerComponent::fallbackSize,
                &PhTextLayerComponent::setFallbackSize)
      .meta(PhMeta::Min, kPhLeastFallbackSize)
      .meta(PhMeta::Max, kPhMostFallbackSize)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How large the letters the font lacks are beside its own: 0.9 is a "
            "tenth smaller.")
      .property("fallbackOffset", &PhTextLayerComponent::fallbackOffset,
                &PhTextLayerComponent::setFallbackOffset)
      .meta(PhMeta::Step, 0.01)
      .meta(
          PhMeta::Description,
          "How far up those letters are moved, as a part of the font size; to "
          "the right in lines that go down.")
      .property("fontSize", &PhTextLayerComponent::fontSize,
                &PhTextLayerComponent::setFontSize)
      .readOnlyProperty("hasGradient", &PhTextLayerComponent::hasGradient)
      .meta(PhMeta::EditorVisible, false)
      .property("fill", &PhTextLayerComponent::fill,
                &PhTextLayerComponent::setFill)
      .meta(PhMeta::Description,
            "Each letter takes its part of a gradient along where it is moved. "
            "None leaves the outline alone.")
      .property("color", &PhTextLayerComponent::color,
                &PhTextLayerComponent::setColor)
      .meta(PhMeta::EditorVisibleWhen, "fill")
      .meta(PhMeta::EditorVisibleEquals, Fill::Solid)
      .property("fillGradient", &PhTextLayerComponent::fillGradient,
                &PhTextLayerComponent::setFillGradient)
      .meta(PhMeta::EditorVisibleWhen, "hasGradient")
      .property("gradientOver", &PhTextLayerComponent::gradientOver,
                &PhTextLayerComponent::setGradientOver)
      .meta(PhMeta::EditorVisibleWhen, "hasGradient")
      .meta(PhMeta::Description,
            "The gradient goes over all of the text once, or over each of its "
            "lines or letters anew. Where it begins and ends is then a place "
            "on each of those.");
  phRegisterShapeGradient(type, {"fill"});
  type.property("align", &PhTextLayerComponent::align,
                &PhTextLayerComponent::setAlign)
      .property("lineSpacing", &PhTextLayerComponent::lineSpacing,
                &PhTextLayerComponent::setLineSpacing)
      .property("letterSpacing", &PhTextLayerComponent::letterSpacing,
                &PhTextLayerComponent::setLetterSpacing)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Added between a letter and the next, as a part of the font size: "
            "0.1 is a tenth of it.")
      .property("wrapLength", &PhTextLayerComponent::wrapLength,
                &PhTextLayerComponent::setWrapLength)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How long a line may be, in pixels of the layer, before it goes on "
            "in the next. 0 is as long as it is. Not for a text along a path.")
      .property("wrapAtPhrases", &PhTextLayerComponent::wrapsAtPhrases,
                &PhTextLayerComponent::setWrapsAtPhrases)
      .meta(PhMeta::Description,
            "Lines of Japanese end with a whole phrase, as in a title. Click "
            "between two letters under the text to part one elsewhere.")
      .property("justified", &PhTextLayerComponent::isJustified,
                &PhTextLayerComponent::setJustified)
      .meta(PhMeta::Description,
            "Lines that go on in the next are as long as the wrap length: what "
            "is missing goes between their words, and between Chinese and "
            "Japanese letters. The last of a paragraph is aligned as ever.")
      .property("closeUpPunctuation",
                &PhTextLayerComponent::closesUpPunctuation,
                &PhTextLayerComponent::setClosesUpPunctuation)
      .meta(
          PhMeta::Description,
          "Brackets, commas and full stops of Chinese and Japanese without the "
          "empty half they have, where two of them meet and at both ends of "
          "a line.")
      .property("hangingPunctuation", &PhTextLayerComponent::hangsPunctuation,
                &PhTextLayerComponent::setHangsPunctuation)
      .meta(PhMeta::Description,
            "A Chinese or Japanese comma or full stop that a line has no room "
            "for stands beyond its end, and takes no letter along to the "
            "next line.")
      .property("ruby", &PhTextLayerComponent::readsRuby,
                &PhTextLayerComponent::setReadsRuby)
      .meta(PhMeta::Description,
            "Small letters over others say how those are read. Write them "
            "behind Chinese characters as 漢字《かんじ》, and behind others "
            "with a bar before the first: ｜Tokyo《とうきょう》. Letters in "
            "two of the brackets have dots over them: 《《so》》.")
      .property("vertical", &PhTextLayerComponent::isVertical,
                &PhTextLayerComponent::setVertical)
      .meta(PhMeta::Description,
            "Lines go down, and from right to left. Aligned left they begin at "
            "the top. Not for a text along a path.")
      .property("uprightDigits", &PhTextLayerComponent::uprightDigits,
                &PhTextLayerComponent::setUprightDigits)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 4)
      .meta(PhMeta::EditorVisibleWhen, "vertical")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description,
            "Numbers of so many digits at most stand upright in such lines, "
            "side by side. Longer ones lie, as Latin letters do.")
      .property("outlineWidth", &PhTextLayerComponent::outlineWidth,
                &PhTextLayerComponent::setOutlineWidth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Of a line around the letters, in pixels of the layer. Half of it "
            "lies outside of them. 0 is none.")
      .readOnlyProperty("hasOutlineGradient",
                        &PhTextLayerComponent::hasOutlineGradient)
      .meta(PhMeta::EditorVisible, false)
      .property("outlineFill", &PhTextLayerComponent::outlineFill,
                &PhTextLayerComponent::setOutlineFill)
      .meta(PhMeta::Description,
            "A gradient of its own, which is as that of the letters.")
      .property("outlineColor", &PhTextLayerComponent::outlineColor,
                &PhTextLayerComponent::setOutlineColor)
      .meta(PhMeta::EditorVisibleWhen, "outlineFill")
      .meta(PhMeta::EditorVisibleEquals, Fill::Solid)
      .property("outlineGradient", &PhTextLayerComponent::outlineGradient,
                &PhTextLayerComponent::setOutlineGradient)
      .meta(PhMeta::EditorVisibleWhen, "hasOutlineGradient")
      .property("outlineGradientOver",
                &PhTextLayerComponent::outlineGradientOver,
                &PhTextLayerComponent::setOutlineGradientOver)
      .meta(PhMeta::EditorVisibleWhen, "hasOutlineGradient")
      .meta(PhMeta::Description,
            "All of the text, or each of its lines or letters, as of the "
            "gradient of the letters.");
  using Text = PhTextLayerComponent;
  phRegisterShapeGradient(
      type,
      {.fill = "outlineFill",
       .has = "hasOutlineGradient",
       .isRound = {"isOutlineGradientRound", &Text::isOutlineGradientRound},
       .hasEnds = {"hasOutlineGradientEnds", &Text::hasOutlineGradientEnds},
       .start = {"outlineGradientStart", &Text::outlineGradientStart,
                 &Text::setOutlineGradientStart},
       .end = {"outlineGradientEnd", &Text::outlineGradientEnd,
               &Text::setOutlineGradientEnd},
       .focus = {"outlineGradientFocus", &Text::outlineGradientFocus,
                 &Text::setOutlineGradientFocus},
       .aspect = {"outlineGradientAspect", &Text::outlineGradientAspect,
                  &Text::setOutlineGradientAspect},
       .spread = {"outlineGradientSpread", &Text::outlineGradientSpread,
                  &Text::setOutlineGradientSpread},
       .offset = {"outlineGradientOffset", &Text::outlineGradientOffset,
                  &Text::setOutlineGradientOffset}});
  type.property("outlineJoin", &PhTextLayerComponent::outlineJoin,
                &PhTextLayerComponent::setOutlineJoin)
      .meta(PhMeta::Description, "The corners of that line.")
      .property("outlineBehind", &PhTextLayerComponent::outlineBehind,
                &PhTextLayerComponent::setOutlineBehind)
      .meta(PhMeta::Description,
            "Has the line behind all of the letters, so that they stay as "
            "bold as they are, and else over them.")
      .readOnlyProperty("contentSize", &PhTextLayerComponent::contentSize)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient);
}
