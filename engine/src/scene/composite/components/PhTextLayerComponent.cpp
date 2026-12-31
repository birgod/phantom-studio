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
#include "scene/composite/components/PhTextPathLayerComponent.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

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

// How much of the room that a line does not need is before it.
float partBefore(PhTextAlign align) {
  return align == PhTextAlign::Left     ? 0.0f
         : align == PhTextAlign::Center ? 0.5f
                                        : 1.0f;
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
  // Where letters have colours of their own, which are then in the shape.
  PhDrawingMaterial2d letterMaterial;
  PhShape2d shape; // glyph triangles normalized to the node [0,1] frame
  uint64_t revision = 0;
  std::vector<PhVectorTransform> parts; // of the layer, as shownParts() has it
  std::optional<PhLayerFrame> frame;    // around them, along a path

  float outlineWidth = 0.0f;
  Join outlineJoin = Join::Round;
  bool outlineBehind = true;
  PhTextMaterial2d outlineMaterial; // holds its colour
  PhShapePaint outlinePaint{PhColor(0.0f, 0.0f, 0.0f, 1.0f)}; // or a gradient
  bool hasOutline() const {
    return outlineWidth > 0.0f && outlinePaint.fill() != Fill::None;
  }
  Ink lineInkOf(const PhTextAnimatorLayerComponent::Letter &letter) const {
    if (outlinePaint.hasGradient())
      return {letter.outlineColor, letter.outlineKept,
              letter.outlineKeptOpacity};
    return {letter.outlineColor};
  }
  PhShape2d outline;
  const PhShapePaint *outlineOf = nullptr; // whose gradient is on that
  Overlay overlay;                         // as it was last asked for
  // Of each letter there was (PhFontFace::keyOf), for a font size of 1, and
  // what they are made for.
  struct Lines {
    std::shared_ptr<const PhFontFace> face;
    float width = 0.0f;
    float othersSize = 1.0f; // PhTextLayout::othersSize
    Join join = Join::Round;
    std::unordered_map<uint64_t, PhGlyphMesh> of;
  } lines;
  // Of all letters of the layout, or of those of them that `letters` has with
  // their whole outline and not yet all of what is inside.
  void
  makeLines(float width,
            std::span<const PhTextAnimatorLayerComponent::Letter> letters = {});
  // The edges of those of which a part is drawn, for a font size of 1.
  struct Edges {
    std::shared_ptr<const PhFontFace> face;
    float off = 0.0f; // at most
    std::unordered_map<uint64_t, PhGlyphContours> of;
  } edges;
  // The line so far around each letter that is on its way, of that width.
  std::unordered_map<size_t, PhGlyphMesh>
  makeParts(std::span<const PhTextAnimatorLayerComponent::Letter> letters,
            float width);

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

void PhTextLayerComponent::Impl::makeLines(
    float width,
    std::span<const PhTextAnimatorLayerComponent::Letter> letters) {
  width /= static_cast<float>(fontSize);
  if (lines.face != laidOutWith || lines.width != width ||
      lines.othersSize != layout.othersSize || lines.join != outlineJoin)
    lines = {laidOutWith, width, layout.othersSize, outlineJoin, {}};
  struct Missing {
    const PhGlyphContours *contours;
    float width; // which is as wide around all, however large they are
    PhGlyphMesh *line;
  };
  std::vector<Missing> missing;
  for (size_t i = 0; i < layout.glyphs.size(); ++i) {
    if (!letters.empty() &&
        (letters[i].drawn < PhTextAnimatorLayerComponent::kOutlined ||
         letters[i].drawn >= 1.0f))
      continue;
    const PhPositionedGlyph &glyph = layout.glyphs[i];
    if (const auto [at, isNew] = lines.of.try_emplace(keyOf(glyph)); isNew)
      missing.push_back({&faceOf(glyph).glyphContours(glyph.glyph),
                         width / layout.sizeOf(glyph), &at->second});
  }
  // Where the width moves that is all of them in every frame.
  eachLetter(missing.size(), [&](size_t i) {
    *missing[i].line =
        lineAround(*missing[i].contours, missing[i].width, outlineJoin);
  });
}

std::unordered_map<size_t, PhGlyphMesh> PhTextLayerComponent::Impl::makeParts(
    std::span<const PhTextAnimatorLayerComponent::Letter> letters,
    float width) {
  width /= static_cast<float>(fontSize);
  // Less than can be seen, as they are made anew in every frame, and that takes
  // ten times as long with all the points a letter has.
  const float off =
      std::clamp(0.0625f / static_cast<float>(fontSize), 1e-4f, 1e-3f);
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
    *mesh =
        lineAlong(edges.of.at(keyOf(layout.glyphs[which])),
                  letter.drawn / PhTextAnimatorLayerComponent::kOutlined,
                  letter.drawnFrom, width / layout.sizeOf(layout.glyphs[which]),
                  outlineJoin, off);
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
      .outlineColor = outlinePaint.hasGradient()
                          ? PhColor(0.0f, 0.0f, 0.0f, 0.0f)
                          : outlineMaterial.color,
      .phrases = phrases,
      .covers = covers,
      .beyond = hasOutline() ? outlineWidth * 0.5f : 0.0f};
  auto letters = PhTextAnimatorLayerComponent::arranged(text, by);
  if (path)
    path->lead(letters, text,
               {-pivot.x() * contentSize.x(),
                (1.0f - pivot.y()) * contentSize.y() - layout.top * size});
  return letters;
}

PhTextLayerComponent::PhTextLayerComponent() : _impl(std::make_unique<Impl>()) {
  _impl->paint.material.isMixed = true;
  _impl->outlinePaint.material.isMixed = true;
  _impl->outlineMaterial.color = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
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
  if (!std::isfinite(width) || _impl->outlineWidth == width)
    return;
  _impl->outlineWidth = width;
  _impl->dirty = true;
  notifyPropertyChanged("outlineWidth");
}
float PhTextLayerComponent::outlineWidth() const { return _impl->outlineWidth; }
bool PhTextLayerComponent::hasOutline() const { return _impl->hasOutline(); }

void PhTextLayerComponent::setOutlineFill(Fill fill) {
  if (!_impl->outlinePaint.setFill(fill))
    return;
  _impl->dirty = true;
  notifyPropertyChanged("outlineFill");
}
PhTextLayerComponent::Fill PhTextLayerComponent::outlineFill() const {
  return _impl->outlinePaint.fill();
}
bool PhTextLayerComponent::hasOutlineGradient() const {
  return _impl->outlinePaint.hasGradient();
}
bool PhTextLayerComponent::isOutlineGradientRound() const {
  return _impl->outlinePaint.isRound();
}
bool PhTextLayerComponent::hasOutlineGradientEnds() const {
  return _impl->outlinePaint.hasEnds();
}
void PhTextLayerComponent::setOutlineGradient(const PhGradient &gradient) {
  if (_impl->outlinePaint.setGradient(gradient))
    notifyPropertyChanged("outlineGradient");
}
PhGradient PhTextLayerComponent::outlineGradient() const {
  return _impl->outlinePaint.gradient();
}
void PhTextLayerComponent::setOutlineGradientStart(const PhVector2f &at) {
  if (_impl->outlinePaint.setStart(at))
    notifyPropertyChanged("outlineGradientStart");
}
PhVector2f PhTextLayerComponent::outlineGradientStart() const {
  return _impl->outlinePaint.start();
}
void PhTextLayerComponent::setOutlineGradientEnd(const PhVector2f &at) {
  if (_impl->outlinePaint.setEnd(at))
    notifyPropertyChanged("outlineGradientEnd");
}
PhVector2f PhTextLayerComponent::outlineGradientEnd() const {
  return _impl->outlinePaint.end();
}
void PhTextLayerComponent::setOutlineGradientFocus(const PhVector2f &at) {
  if (_impl->outlinePaint.setFocus(at))
    notifyPropertyChanged("outlineGradientFocus");
}
PhVector2f PhTextLayerComponent::outlineGradientFocus() const {
  return _impl->outlinePaint.focus();
}
void PhTextLayerComponent::setOutlineGradientAspect(float aspect) {
  if (_impl->outlinePaint.setAspect(aspect))
    notifyPropertyChanged("outlineGradientAspect");
}
float PhTextLayerComponent::outlineGradientAspect() const {
  return _impl->outlinePaint.aspect();
}
void PhTextLayerComponent::setOutlineGradientSpread(Spread spread) {
  if (_impl->outlinePaint.setSpread(spread))
    notifyPropertyChanged("outlineGradientSpread");
}
PhTextLayerComponent::Spread
PhTextLayerComponent::outlineGradientSpread() const {
  return _impl->outlinePaint.spread();
}
void PhTextLayerComponent::setOutlineGradientOffset(float offset) {
  if (_impl->outlinePaint.setOffset(offset))
    notifyPropertyChanged("outlineGradientOffset");
}
float PhTextLayerComponent::outlineGradientOffset() const {
  return _impl->outlinePaint.offset();
}

void PhTextLayerComponent::setOutlineColor(const PhColor &color) {
  if (_impl->outlineMaterial.color == color)
    return;
  _impl->outlineMaterial.color = color;
  if (!_impl->animators.empty())
    _impl->dirty = true;
  notifyPropertyChanged("outlineColor");
}
PhColor PhTextLayerComponent::outlineColor() const {
  return _impl->outlineMaterial.color;
}

void PhTextLayerComponent::setOutlineJoin(Join join) {
  if (_impl->outlineJoin == join)
    return;
  _impl->outlineJoin = join;
  _impl->dirty = true;
  notifyPropertyChanged("outlineJoin");
}
PhTextLayerComponent::Join PhTextLayerComponent::outlineJoin() const {
  return _impl->outlineJoin;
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
  for (PhShape2d *shape : {&_impl->shape, &_impl->outline}) {
    shape->vertices.clear();
    shape->indices.clear();
    shape->layout = PhVertexLayout2d::Pos;
    shape->revision = ++_impl->revision;
  }
  _impl->outlineOf = nullptr;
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
  const bool hasLineGradient = hasLine && _impl->outlinePaint.hasGradient();
  // Normalize pixel-space glyph coords to the node [0,1] frame so the generic
  // renderer's getRenderMatrix (node.size == contentSize) reproduces the exact
  // pixel placement (pivot cancels; fontSize cancels — geometry is scale-free).
  // `places` takes a glyph's outline to pixels.
  const auto inLayer = [&](const PhVectorTransform &places) {
    return _impl->inLayer(places);
  };
  const auto put = [&](PhShape2d &shape, const PhGlyphMesh &mesh,
                       const PhPositionedGlyph &glyph,
                       const PhVectorTransform &places, const Ink &ink) {
    if (mesh.vertices.empty())
      return;
    const PhVectorTransform m = inLayer(places), home = _impl->home(glyph);
    auto &verts = shape.vertices;
    auto &indices = shape.indices;
    const bool mixed = shape.layout == PhVertexLayout2d::PosUVMix;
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
  if (hasLineGradient) {
    _impl->outline.layout = PhVertexLayout2d::PosUVMix;
    _impl->outlineOf = &_impl->outlinePaint;
  }
  if (hasLine)
    _impl->makeLines(_impl->outlineWidth);
  if (_impl->animators.empty() && !_impl->path && !_impl->counted) {
    const Ink all{PhColor(0.0f, 0.0f, 0.0f, 0.0f), 1.0f, 1.0f};
    for (const PhPositionedGlyph &pg : layout.glyphs) {
      const auto &[a, b, c, d] = pg.shape;
      const PhVectorTransform places{a * fs, b * fs,    c * fs,
                                     d * fs, pg.x * fs, pg.y * fs};
      if (fill() != Fill::None)
        put(_impl->shape, _impl->faceOf(pg).glyphMesh(pg.glyph), pg, places,
            all);
      if (hasLine)
        put(_impl->outline, _impl->lines.of.at(_impl->keyOf(pg)), pg, places,
            all);
    }
    return;
  }
  auto letters = _impl->arrange(
      _impl->animators, layer() ? layer()->pivot() : PhVector2f(0.0f, 0.0f));
  struct Inks {
    Ink inside, line;
  };
  std::vector<Inks> inks;
  inks.reserve(letters.size());
  for (const auto &letter : letters)
    inks.push_back({_impl->inkOf(letter), _impl->lineInkOf(letter)});
  // Those of which only a part is drawn are without what is inside, and in a
  // text with no outline have a line of their own until that is there.
  const auto unfinished = std::ranges::find_if(
      letters, [](const auto &letter) { return letter.drawn < 1.0f; });
  std::unordered_map<size_t, PhGlyphMesh> begun;
  if (unfinished != letters.end()) {
    const float width = hasLine ? _impl->outlineWidth
                        : unfinished->drawnWidth > 0.0f
                            ? unfinished->drawnWidth
                            : std::max(fs / 40.0f, 1.0f);
    begun = _impl->makeParts(letters, width);
    if (!hasLine)
      _impl->makeLines(width, letters);
    constexpr float kOutlined = PhTextAnimatorLayerComponent::kOutlined;
    for (size_t i = 0; i < letters.size(); ++i) {
      const float drawn = letters[i].drawn;
      const float inside =
          std::max((drawn - kOutlined) / (1.0f - kOutlined), 0.0f);
      if (!hasLine)
        inks[i].line = inks[i].inside.faded(1.0f - inside * inside);
      if (drawn <= 0.0f)
        inks[i].line = inks[i].line.faded(0.0f);
      inks[i].inside = inks[i].inside.faded(inside);
    }
    if (!hasLine) {
      _impl->outline.layout =
          hasGradient ? PhVertexLayout2d::PosUVMix : PhVertexLayout2d::PosPaint;
      _impl->outlineOf = hasGradient ? &_impl->paint : nullptr;
    }
  }
  // Those with colours of their own have them in the shape.
  if (!hasGradient && std::ranges::any_of(inks, [&](const Inks &ink) {
        return ink.inside.color != color();
      }))
    _impl->shape.layout = PhVertexLayout2d::PosPaint;
  if (_impl->outline.layout == PhVertexLayout2d::Pos &&
      std::ranges::any_of(inks, [&](const Inks &ink) {
        return ink.line.color != outlineColor();
      }))
    _impl->outline.layout = PhVertexLayout2d::PosPaint;
  // Letters that only come and go are looked for where they belong as well, and
  // a number is where it will be.
  if (!_impl->path)
    _impl->parts.push_back(PhVectorTransforms::kIdentity);
  const float descent = font.metrics().descent;
  for (size_t i = 0; i < letters.size(); ++i) {
    const auto &places = letters[i].places;
    const auto &[own, line] = inks[i];
    if (!std::ranges::all_of(places, [](float m) { return std::isfinite(m); }))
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
    const auto putSeen = [&](PhShape2d &shape, const PhGlyphMesh &mesh,
                             const Ink &with) {
      std::optional<PhGlyphMesh> rest;
      for (const PhVectorTransform &window : letters[i].windows) {
        const auto back = PhVectorTransforms::inverted(window);
        if (!back)
          return;
        if (auto less = within(rest ? *rest : mesh,
                               PhVectorTransforms::joined(places, *back)))
          rest = std::move(less);
      }
      put(shape, rest ? *rest : mesh, glyph, places, with);
    };
    if (_impl->shape.layout == PhVertexLayout2d::Pos || own.isSeen())
      putSeen(_impl->shape, _impl->faceOf(glyph).glyphMesh(glyph.glyph), own);
    if ((hasLine || unfinished != letters.end()) &&
        (_impl->outline.layout == PhVertexLayout2d::Pos || line.isSeen())) {
      const auto part = begun.find(i);
      putSeen(_impl->outline,
              part != begun.end() ? part->second
                                  : _impl->lines.of.at(_impl->keyOf(glyph)),
              line);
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
  const auto paintOf = [&](const PhShapePaint &of, const Ink &ink,
                           const PhPositionedGlyph &glyph) {
    PhVectorDocument::Paint paint;
    paint.color = ink.color;
    if (!of.hasGradient())
      return paint;
    paint = of.material.paint;
    paint.toGradient = joined(_impl->home(glyph), paint.toGradient);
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
    for (const PhVectorTransform &window : letter.windows) {
      const auto toWindow = inverted(window);
      isSeen = isSeen && toWindow;
      if (!toWindow)
        break;
      // Only where it cuts anything off.
      const auto rest =
          within(face.glyphMesh(glyph.glyph), joined(letter.places, *toWindow));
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
    const Ink ink = _impl->inkOf(letter), line = _impl->lineInkOf(letter);
    const bool isFilled = ink.isSeen();
    const bool hasLine = hasOutline() && line.isSeen();
    const auto drawLine = [&](Node &on) {
      on.stroke = paintOf(_impl->outlinePaint, line, glyph);
      on.pen.width = _impl->outlineWidth / (size * layout.sizeOf(glyph));
      on.pen.join = _impl->outlineJoin;
    };
    if (hasLine && (_impl->outlineBehind || !isFilled))
      drawLine(lines.children.emplace_back(node));
    if (!isFilled)
      continue;
    node.fill = paintOf(_impl->paint, ink, glyph);
    if (hasLine && !_impl->outlineBehind)
      drawLine(node);
    fills.children.push_back(std::move(node));
  }
  if (!lines.children.empty())
    made.root.children.push_back(std::move(lines));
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
  if (_impl->outline.empty())
    return {};
  const PhMaterial2d *material = &_impl->outlineMaterial;
  if (_impl->outline.layout == PhVertexLayout2d::PosPaint)
    material = &_impl->letterMaterial;
  else if (_impl->outlineOf)
    material = &_impl->outlineOf->material;
  _impl->overlay = {&_impl->outline, material, _impl->outlineBehind};
  return {&_impl->overlay, 1};
}

void PhTextLayerComponent::onUpdateContent() {
  _impl->animators.clear();
  std::vector<uint64_t> arranged;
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
      }
    }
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
  _impl->paint.update(_impl->contentSize);
  _impl->outlinePaint.update(_impl->contentSize);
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
            "A gradient goes over all of the text, and each letter takes its "
            "part of it along where it is moved. None leaves the outline "
            "alone.")
      .property("color", &PhTextLayerComponent::color,
                &PhTextLayerComponent::setColor)
      .meta(PhMeta::EditorVisibleWhen, "fill")
      .meta(PhMeta::EditorVisibleEquals, Fill::Solid)
      .property("fillGradient", &PhTextLayerComponent::fillGradient,
                &PhTextLayerComponent::setFillGradient)
      .meta(PhMeta::EditorVisibleWhen, "hasGradient");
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
            "A gradient of its own, which goes over all of the text as that of "
            "the letters does.")
      .property("outlineColor", &PhTextLayerComponent::outlineColor,
                &PhTextLayerComponent::setOutlineColor)
      .meta(PhMeta::EditorVisibleWhen, "outlineFill")
      .meta(PhMeta::EditorVisibleEquals, Fill::Solid)
      .property("outlineGradient", &PhTextLayerComponent::outlineGradient,
                &PhTextLayerComponent::setOutlineGradient)
      .meta(PhMeta::EditorVisibleWhen, "hasOutlineGradient");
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
