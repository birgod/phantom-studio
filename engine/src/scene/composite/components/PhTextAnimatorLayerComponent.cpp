#include "scene/composite/components/PhTextAnimatorLayerComponent.hpp"

#include "core/PhCodePoints.hpp"
#include "font/PhTextPhrases.hpp"
#include "math/PhNoise.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <optional>
#include <utility>

namespace {

using Animator = PhTextAnimatorLayerComponent;
using Unit = Animator::Unit;
using Order = Animator::Order;
using Falloff = Animator::Falloff;

bool isSpace(char32_t c) { return phIsSpace(c) || c == kPhZeroWidthSpace; }

// Which one each glyph is of, from 0 on; -1 for a space between them.
struct Units {
  std::vector<int> of;
  int count = 0;
};
Units unitsOf(const PhTextLayout &layout, Unit unit,
              std::span<const uint32_t> phrases) {
  Units units;
  units.of.assign(layout.glyphs.size(), -1);
  // As they are read, which is not always from left to right.
  std::vector<size_t> order(layout.glyphs.size());
  std::iota(order.begin(), order.end(), size_t{0});
  std::ranges::stable_sort(order, {},
                           [&](size_t i) { return layout.glyphs[i].cluster; });
  int line = -1;
  bool begins = true;
  bool isBlank = false;
  std::optional<uint32_t> cluster;
  auto phrase = phrases.begin();
  for (const size_t i : order) {
    const PhPositionedGlyph &glyph = layout.glyphs[i];
    // A mark goes with its letter, and what only joins two with the first.
    if (std::exchange(cluster, glyph.cluster) == glyph.cluster ||
        (glyph.codepoint == kPhWordJoiner && units.count > 0)) {
      units.of[i] = isBlank ? -1 : units.count - 1;
      continue;
    }
    isBlank = unit != Unit::Characters && unit != Unit::Lines &&
              isSpace(glyph.codepoint);
    if (glyph.line != line)
      begins = true;
    line = glyph.line;
    if (unit == Unit::Phrases)
      for (; phrase != phrases.end() && *phrase <= glyph.cluster; ++phrase)
        begins = true;
    if (isBlank) {
      begins = true;
      continue;
    }
    if (begins || unit == Unit::Letters || unit == Unit::Characters)
      ++units.count;
    begins = false;
    units.of[i] = units.count - 1;
  }
  return units;
}

// When the turn of each is: 0 for the first.
std::vector<double> ranksOf(int count, Order order, int seed) {
  std::vector<double> ranks(count);
  std::iota(ranks.begin(), ranks.end(), 0.0);
  const double last = count - 1;
  switch (order) {
  case Order::Forward:
    break;
  case Order::Backward:
    for (double &rank : ranks)
      rank = last - rank;
    break;
  case Order::FromMiddle:
    for (double &rank : ranks)
      rank = std::floor(std::abs(rank - last * 0.5));
    break;
  case Order::ToMiddle:
    for (double &rank : ranks)
      rank = std::min(rank, last - rank);
    break;
  case Order::Random: {
    std::vector<int> turns(count);
    std::iota(turns.begin(), turns.end(), 0);
    std::vector<double> chance(count);
    for (int i = 0; i < count; ++i)
      chance[i] = PhNoise::random(i, static_cast<uint64_t>(seed));
    std::ranges::stable_sort(turns, {}, [&](int i) { return chance[i]; });
    for (int i = 0; i < count; ++i)
      ranks[turns[i]] = i;
    break;
  }
  }
  return ranks;
}

// How much one from `from` to `to` has of a range.
double within(Falloff falloff, double from, double to, double start,
              double end) {
  if (falloff == Falloff::Square)
    return std::clamp((std::min(to, end) - std::max(from, start)) / (to - from),
                      0.0, 1.0);
  const double middle = (from + to) * 0.5;
  const double along = end > start ? (middle - start) / (end - start)
                                   : (middle < start ? 0.0 : 1.0);
  const double t = std::clamp(along, 0.0, 1.0);
  switch (falloff) {
  case Falloff::RampUp:
    return t;
  case Falloff::RampDown:
    return 1.0 - t;
  case Falloff::Triangle:
    return 1.0 - std::abs(2.0 * t - 1.0);
  case Falloff::Round:
    return std::sqrt(std::max(0.0, 1.0 - (2.0 * t - 1.0) * (2.0 * t - 1.0)));
  case Falloff::Smooth:
    return 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * t);
  case Falloff::Square:
    break;
  }
  return 0.0;
}

PhColor mixed(const PhColor &from, const PhColor &to, float part) {
  return {std::lerp(from.r, to.r, part), std::lerp(from.g, to.g, part),
          std::lerp(from.b, to.b, part), std::lerp(from.a, to.a, part)};
}

} // namespace

// ── Settings ─────────────────────────────────────────────────────────────────

void Animator::setOverlap(float overlap) {
  change(_overlap, std::clamp(overlap, 0.0f, 1.0f), "overlap");
}
void Animator::setDuration(float seconds) {
  if (!std::isfinite(seconds))
    return;
  change(_duration, std::max(seconds, 0.0f), "duration");
}
void Animator::setSmoothness(float smoothness) {
  change(_smoothness, std::clamp(smoothness, 0.0f, 1.0f), "smoothness");
}
void Animator::setWiggle(float part) {
  change(_wiggle, std::clamp(part, 0.0f, 1.0f), "wiggle");
}
void Animator::setWiggleSpeed(float speed) {
  change(_wiggleSpeed, speed, "wiggleSpeed");
}
void Animator::setOpacity(float opacity) {
  change(_opacity, std::clamp(opacity, 0.0f, 1.0f), "opacity");
}
void Animator::setDrawn(float part) {
  if (std::isfinite(part))
    change(_drawn, std::clamp(part, 0.0f, 1.0f), "drawn");
}
void Animator::setDrawnWidth(float width) {
  if (std::isfinite(width))
    change(_drawnWidth, std::max(width, 0.0f), "drawnWidth");
}

// ── Time ─────────────────────────────────────────────────────────────────────

bool Animator::isDone() const {
  return _selection != Selection::Sequence || _duration <= 0.0f ||
         _progress + _playing.gone() >= 1.0;
}
bool Animator::hasLiveContent() const {
  return !isDone() || (_wiggle > 0.0f && _wiggleSpeed != 0.0f);
}
void Animator::onRewind() {
  const bool played = _playing.rewind();
  if (_wiggling.rewind() || played)
    touch();
}
void Animator::lookAround() {
  const PhScene *scene = layer() ? layer()->scene() : nullptr;
  const bool plays = _playing.goOn(scene, isDone() ? 0.0f : 1.0f / _duration);
  const bool wiggles =
      _wiggling.goOn(scene, _wiggle > 0.0f ? _wiggleSpeed : 0.0f);
  if (plays || wiggles)
    touch();
}

// ── How much each has ────────────────────────────────────────────────────────

std::vector<float> Animator::amounts(int count) const {
  std::vector<float> all(count);
  if (count == 0)
    return all;
  const std::vector<double> ranks = ranksOf(count, _order, _seed);
  const double last = *std::ranges::max_element(ranks);
  if (_selection == Selection::Sequence) {
    const double progress = std::clamp(
        _progress + (_duration > 0.0f ? _playing.gone() : 0.0), 0.0, 1.0);
    // What each takes, and how long after the one before it begins.
    const double takes = 1.0 / (1.0 + last * (1.0 - _overlap));
    const double after = takes * (1.0 - _overlap);
    for (int i = 0; i < count; ++i) {
      const double gone = PhTween::ease(
          PhTween::clamp01((progress - ranks[i] * after) / takes), _easing);
      all[i] = static_cast<float>(_leaving ? gone : 1.0 - gone);
    }
  } else {
    const double start = std::min(_start, _end) + _offset;
    const double end = std::max(_start, _end) + _offset;
    for (int i = 0; i < count; ++i)
      all[i] = static_cast<float>(within(_falloff, ranks[i] / (last + 1.0),
                                         (ranks[i] + 1.0) / (last + 1.0), start,
                                         end));
    if (_falloff == Falloff::Square && _smoothness < 1.0f)
      for (float &amount : all)
        amount = std::clamp(
            (amount - 0.5f) / std::max(_smoothness, 1e-6f) + 0.5f, 0.0f, 1.0f);
  }
  for (float &amount : all)
    amount *= _amount;
  return all;
}

float Animator::ofChannel(float amount, int unit, Channel channel) const {
  if (_wiggle <= 0.0f)
    return amount;
  const uint64_t seed = static_cast<uint64_t>(_seed) * 1000003u +
                        static_cast<uint64_t>(unit) * 8u +
                        static_cast<uint64_t>(channel);
  // They do not all turn at the same time.
  const double when =
      _wiggling.gone() + _wigglePhase + PhNoise::random(-1.0, seed);
  return amount * std::lerp(1.0f,
                            static_cast<float>(PhNoise::smooth(when, seed)),
                            _wiggle);
}

// ── What becomes of the text ─────────────────────────────────────────────────

std::vector<Animator::Letter>
Animator::arranged(const Text &text,
                   std::span<const Animator *const> animators) {
  const std::vector<PhPositionedGlyph> &glyphs = text.layout.glyphs;
  const size_t count = glyphs.size();
  constexpr Unit kUnits[] = {Unit::Letters, Unit::Characters, Unit::Phrases,
                             Unit::Words, Unit::Lines};
  Units units[std::size(kUnits)];
  std::vector<std::vector<float>> amounts;
  for (const Animator *animator : animators) {
    Units &of = units[static_cast<size_t>(animator->_unit)];
    if (of.of.empty())
      of = unitsOf(text.layout, animator->_unit, text.phrases);
    amounts.push_back(animator->amounts(of.count));
  }

  // First how far apart they are: all else is about where they then are.
  // That is from left to right, or down.
  const bool isVertical = text.layout.isVertical;
  std::vector<float> along(count);
  for (size_t i = 0; i < count; ++i)
    along[i] = (isVertical ? glyphs[i].along : glyphs[i].x) * text.fontSize;
  std::vector<float> after(count, 0.0f);
  bool spaced = false;
  for (size_t a = 0; a < animators.size(); ++a) {
    const Animator &animator = *animators[a];
    if (animator._letterSpacing == 0.0f)
      continue;
    spaced = true;
    const Units &of = units[static_cast<size_t>(animator._unit)];
    float by = 0.0f;
    for (size_t i = 0; i < count; ++i) {
      if (i > 0 && glyphs[i].line != glyphs[i - 1].line)
        by = 0.0f;
      // A space has what the letter before it has.
      if (const int unit = of.of[i]; unit >= 0)
        by = animator._letterSpacing *
             animator.ofChannel(amounts[a][unit], unit, Channel::Spacing);
      // Nothing comes between a letter and its marks.
      if (i + 1 == count || glyphs[i + 1].cluster != glyphs[i].cluster)
        after[i] += by;
    }
  }
  for (size_t from = 0, to; spaced && from < count; from = to) {
    float wider = 0.0f;
    for (to = from; to < count && glyphs[to].line == glyphs[from].line; ++to) {
      along[to] += wider;
      if (to + 1 < count && glyphs[to + 1].line == glyphs[from].line)
        wider += after[to];
    }
    const float back = text.align == PhTextAlign::Left     ? 0.0f
                       : text.align == PhTextAlign::Center ? wider * 0.5f
                                                           : wider;
    for (size_t i = from; i < to; ++i)
      along[i] -= back;
  }

  std::vector<Letter> letters(count);
  for (size_t first = 0, end; first < count; first = end) {
    // Of a letter and its marks as one.
    float from = std::numeric_limits<float>::max(),
          to = std::numeric_limits<float>::lowest();
    for (end = first;
         end < count && glyphs[end].cluster == glyphs[first].cluster; ++end) {
      // It goes with its letter, and does not make it longer.
      if (glyphs[end].isRuby)
        continue;
      from = std::min(from, along[end]);
      to = std::max(to, along[end] + glyphs[end].advance * text.fontSize);
    }
    for (size_t i = first; i < end; ++i) {
      const PhPositionedGlyph &glyph = glyphs[i];
      const float size = text.fontSize, middle = (from + to) * 0.5f;
      const auto &[a, b, c, d] = glyph.shape;
      PhVectorTransform places{a * size, b * size, c * size,
                               d * size, along[i], glyph.y * size};
      if (isVertical) {
        places[4] = glyph.x * size;
        places[5] = (glyph.y + glyph.along) * size - along[i];
      }
      const float base = glyph.baseline * size;
      letters[i] = {places,
                    text.color,
                    text.outlineColor,
                    isVertical ? PhVector2f(base, -middle)
                               : PhVector2f(middle, base),
                    1.0f,
                    DrawnFrom::Start,
                    0.0f,
                    {}};
    }
  }

  // Where each is before anything moves it, and all that is in its line.
  struct Extent {
    PhVector2f least{std::numeric_limits<float>::max(),
                     std::numeric_limits<float>::max()};
    PhVector2f most{std::numeric_limits<float>::lowest(),
                    std::numeric_limits<float>::lowest()};
    void add(const PhVector2f &p) {
      least = {std::min(least.x(), p.x()), std::min(least.y(), p.y())};
      most = {std::max(most.x(), p.x()), std::max(most.y(), p.y())};
    }
  };
  std::vector<Extent> covered, lines;
  if (text.covers.size() == count &&
      std::ranges::any_of(animators, &Animator::_masked)) {
    covered.resize(count);
    for (size_t i = 0; i < count; ++i) {
      const size_t line = static_cast<size_t>(std::max(glyphs[i].line, 0));
      lines.resize(std::max(lines.size(), line + 1));
      const PhRectf &box = text.covers[i];
      if (box.isEmpty())
        continue;
      for (const float x : {box.min().x(), box.max().x()})
        for (const float y : {box.min().y(), box.max().y()}) {
          const PhVector2f at =
              PhVectorTransforms::moved(letters[i].places, {x, y});
          covered[i].add(at);
          lines[line].add(at);
        }
    }
  }

  // Letters within their phrase, that within its word and that within its line,
  // as a word with no spaces in it has several phrases. Those of one kind turn
  // about where they are in the text, wherever another has moved them.
  for (const Unit unit : kUnits) {
    const Units &of = units[static_cast<size_t>(unit)];
    if (of.count == 0)
      continue;
    struct Piece {
      float from = std::numeric_limits<float>::max();
      float to = std::numeric_limits<float>::lowest();
      float base = 0.0f;
      PhVectorTransform turned = PhVectorTransforms::kIdentity;
      PhVector2f moved{0.0f, 0.0f};
      bool isMasked = false;
      Extent seen;
      size_t line = 0;
    };
    std::vector<Piece> pieces(of.count);
    for (size_t i = 0; i < count; ++i) {
      if (of.of[i] < 0)
        continue;
      Piece &piece = pieces[of.of[i]];
      if (!glyphs[i].isRuby) {
        piece.from = std::min(piece.from, along[i]);
        piece.to =
            std::max(piece.to, along[i] + glyphs[i].advance * text.fontSize);
      }
      piece.base = glyphs[i].baseline * text.fontSize;
      if (covered.empty())
        continue;
      piece.line = static_cast<size_t>(std::max(glyphs[i].line, 0));
      if (covered[i].least.x() <= covered[i].most.x()) {
        piece.seen.add(covered[i].least);
        piece.seen.add(covered[i].most);
      }
    }
    for (size_t a = 0; a < animators.size(); ++a) {
      const Animator &animator = *animators[a];
      if (animator._unit != unit)
        continue;
      const auto part = [&](int i, Channel channel) {
        return animator.ofChannel(amounts[a][i], i, channel);
      };
      for (int i = 0; i < of.count; ++i) {
        Piece &piece = pieces[i];
        piece.isMasked |= animator._masked && amounts[a][i] != 0.0f;
        piece.moved = PhVector2f(
            piece.moved.x() + animator._position.x() * part(i, Channel::X),
            piece.moved.y() + animator._position.y() * part(i, Channel::Y));
        const float x = animator._anchor.x(), y = animator._anchor.y();
        const PhVector2f anchor =
            isVertical
                ? PhVector2f(piece.base + (x - 0.5f) * text.fontSize,
                             -std::lerp(piece.to, piece.from, y))
                : PhVector2f(std::lerp(piece.from, piece.to, x),
                             piece.base + y * text.capHeight * text.fontSize);
        const float larger = part(i, Channel::Scale);
        piece.turned = PhVectorTransforms::joined(
            piece.turned,
            PhVectorTransforms::placing(
                anchor, anchor, animator._rotation * part(i, Channel::Rotation),
                {1.0f + (animator._scale.x() - 1.0f) * larger,
                 1.0f + (animator._scale.y() - 1.0f) * larger}));
      }
      if (animator._drawn < 1.0f)
        for (size_t i = 0; i < count; ++i) {
          if (of.of[i] < 0)
            continue;
          const float by =
              std::lerp(1.0f, animator._drawn,
                        std::clamp(part(of.of[i], Channel::Drawn), 0.0f, 1.0f));
          if (by >= 1.0f)
            continue;
          letters[i].drawn *= by;
          letters[i].drawnFrom = animator._drawnFrom;
          letters[i].drawnWidth = animator._drawnWidth;
        }
      if (animator._opacity == 1.0f && !animator._recolors &&
          !animator._recolorsOutline)
        continue;
      for (size_t i = 0; i < count; ++i) {
        const int which = of.of[i];
        if (which < 0)
          continue;
        PhColor &color = letters[i].color, &line = letters[i].outlineColor;
        if (animator._recolors) {
          const float by = std::clamp(part(which, Channel::Color), 0.0f, 1.0f);
          color = mixed(color, animator._color, by);
          letters[i].kept *= 1.0f - by;
          letters[i].keptOpacity *= 1.0f - by;
        }
        if (animator._recolorsOutline) {
          const float by =
              std::clamp(part(which, Channel::OutlineColor), 0.0f, 1.0f);
          line = mixed(line, animator._outlineColor, by);
          letters[i].outlineKept *= 1.0f - by;
          letters[i].outlineKeptOpacity *= 1.0f - by;
        }
        const float opacity =
            std::lerp(1.0f, animator._opacity,
                      std::clamp(part(which, Channel::Opacity), 0.0f, 1.0f));
        color.a *= opacity;
        letters[i].keptOpacity *= opacity;
        line.a *= opacity;
        letters[i].outlineKeptOpacity *= opacity;
        letters[i].opacity *= opacity;
      }
    }
    for (size_t i = 0; i < count; ++i) {
      if (of.of[i] < 0)
        continue;
      const Piece &piece = pieces[of.of[i]];
      Letter &letter = letters[i];
      const auto move = [&](PhVectorTransform &places) {
        places = PhVectorTransforms::joined(places, piece.turned);
        places[4] += piece.moved.x();
        places[5] += piece.moved.y();
      };
      move(letter.places);
      std::ranges::for_each(letter.windows, move);
      if (!piece.isMasked || covered.empty() ||
          piece.seen.least.x() > piece.seen.most.x())
        continue;
      // As long as it is and as high as its line.
      Extent window = piece.seen;
      const Extent &line = lines[piece.line];
      if (isVertical) {
        window.add({line.least.x(), -piece.to});
        window.add({line.most.x(), -piece.from});
      } else {
        window.add({piece.from, line.least.y()});
        window.add({piece.to, line.most.y()});
      }
      const PhVector2f by(text.beyond, text.beyond);
      const PhVector2f least(window.least - by), most(window.most + by);
      letter.windows.push_back({most.x() - least.x(), 0.0f, 0.0f,
                                most.y() - least.y(), least.x(), least.y()});
    }
  }
  return letters;
}

int Animator::countOf(const std::string &text, Unit unit) {
  const std::vector<char32_t> points = phDecodeUtf8(text);
  // As if each were a glyph of its own.
  PhTextLayout layout;
  int line = 0;
  uint32_t cluster = 0;
  for (size_t i = 0; i < points.size(); ++i) {
    if (points[i] == U'\n') {
      ++line;
      continue;
    }
    // What is joined to the one before is of that.
    const bool isJoined = i > 0 && points[i - 1] == 0x200D;
    if (!isJoined && !phIsMark(points[i]))
      cluster = static_cast<uint32_t>(i);
    layout.glyphs.push_back(
        {.codepoint = points[i], .cluster = cluster, .line = line});
  }
  std::vector<uint32_t> phrases;
  if (unit == Unit::Phrases)
    phrases = phPhraseStarts({points.data(), points.size()});
  return unitsOf(layout, unit, phrases).count;
}

PH_REGISTRATION {
  PhType<Animator>("TextAnimatorLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::RequiresComponents, "TextLayerComponent")
      .typeMeta(PhMeta::Label, "Text Animator")
      .typeMeta(PhMeta::Description,
                "Moves the letters of a Text one by one. Say where they come "
                "from (position, scale, opacity ...) and put keys on the "
                "progress. Several do so together.")
      .beginEnum<Unit>("TextAnimatorUnit")
      .value("Letters", Unit::Letters)
      .value("Words", Unit::Words)
      .value("Lines", Unit::Lines)
      .value("Characters", Unit::Characters)
      .value("Phrases", Unit::Phrases)
      .endEnum()
      .beginEnum<Animator::Selection>("TextAnimatorSelection")
      .value("Sequence", Animator::Selection::Sequence)
      .value("Range", Animator::Selection::Range)
      .endEnum()
      .beginEnum<Order>("TextAnimatorOrder")
      .value("Forward", Order::Forward)
      .value("Backward", Order::Backward)
      .value("FromMiddle", Order::FromMiddle)
      .value("ToMiddle", Order::ToMiddle)
      .value("Random", Order::Random)
      .endEnum()
      .beginEnum<Falloff>("TextAnimatorFalloff")
      .value("Square", Falloff::Square)
      .value("RampUp", Falloff::RampUp)
      .value("RampDown", Falloff::RampDown)
      .value("Triangle", Falloff::Triangle)
      .value("Round", Falloff::Round)
      .value("Smooth", Falloff::Smooth)
      .endEnum()
      .beginEnum<Animator::DrawnFrom>("TextAnimatorDrawnFrom")
      .value("Start", Animator::DrawnFrom::Start)
      .value("Middle", Animator::DrawnFrom::Middle)
      .value("End", Animator::DrawnFrom::End)
      .endEnum()
      .property("unit", &Animator::unit, &Animator::setUnit)
      .meta(PhMeta::Description,
            "What moves as one piece. Words are what is between spaces. "
            "Phrases are too, and parts of a Japanese text, which has none: "
            "put a zero width space (U+200B) where it is to be parted, and a "
            "word joiner (U+2060) where not. Characters are letters, but "
            "spaces take their turn as well.")
      .property("selection", &Animator::selection, &Animator::setSelection)
      .meta(PhMeta::Description,
            "Sequence brings one after the other to its place in the text. "
            "Range changes those in a part of the text, which can be moved "
            "along it.")
      .property("order", &Animator::order, &Animator::setOrder)
      .property("progress", &Animator::progress, &Animator::setProgress)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::EditorVisibleWhen, "selection")
      .meta(PhMeta::EditorVisibleEquals, Animator::Selection::Sequence)
      .meta(PhMeta::Description,
            "0 is before the first of them begins, and 1 when all are done. "
            "Put keys on this.")
      .property("overlap", &Animator::overlap, &Animator::setOverlap)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::EditorVisibleWhen, "selection")
      .meta(PhMeta::EditorVisibleEquals, Animator::Selection::Sequence)
      .meta(PhMeta::Description,
            "At 0 each begins when the one before is done, at 1 all begin at "
            "once.")
      .property("easing", &Animator::easing, &Animator::setEasing)
      .meta(PhMeta::EditorVisibleWhen, "selection")
      .meta(PhMeta::EditorVisibleEquals, Animator::Selection::Sequence)
      .meta(PhMeta::Description, "How each of them goes.")
      .property("leaving", &Animator::leaving, &Animator::setLeaving)
      .meta(PhMeta::EditorVisibleWhen, "selection")
      .meta(PhMeta::EditorVisibleEquals, Animator::Selection::Sequence)
      .meta(PhMeta::Description,
            "They begin at their places in the text and go away from them.")
      .property("duration", &Animator::duration, &Animator::setDuration)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::EditorVisibleWhen, "selection")
      .meta(PhMeta::EditorVisibleEquals, Animator::Selection::Sequence)
      .meta(PhMeta::Description,
            "Has the progress go on by itself, from 0 to 1 in so many seconds "
            "once the layer is shown. At 0 only the progress moves them.")
      .property("start", &Animator::start, &Animator::setStart)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::EditorVisibleWhen, "selection")
      .meta(PhMeta::EditorVisibleEquals, Animator::Selection::Range)
      .meta(PhMeta::Description, "As a part of the text: 0 to 1.")
      .property("end", &Animator::end, &Animator::setEnd)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::EditorVisibleWhen, "selection")
      .meta(PhMeta::EditorVisibleEquals, Animator::Selection::Range)
      .property("offset", &Animator::offset, &Animator::setOffset)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::EditorVisibleWhen, "selection")
      .meta(PhMeta::EditorVisibleEquals, Animator::Selection::Range)
      .meta(PhMeta::Description, "Moves both along the text: 1 is all of it.")
      .property("falloff", &Animator::falloff, &Animator::setFalloff)
      .meta(PhMeta::EditorVisibleWhen, "selection")
      .meta(PhMeta::EditorVisibleEquals, Animator::Selection::Range)
      .meta(PhMeta::Description,
            "How much those from its start to its end are changed.")
      .property("smoothness", &Animator::smoothness, &Animator::setSmoothness)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::EditorVisibleWhen, "falloff")
      .meta(PhMeta::EditorVisibleEquals, Falloff::Square)
      .meta(PhMeta::Description,
            "At 1 a letter the range reaches in part is changed in part. At 0 "
            "each is changed all at once, as if it was typed.")
      .property("amount", &Animator::amount, &Animator::setAmount)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "Of all that is done to them.")
      .property("position", &Animator::position, &Animator::setPosition)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description, "In pixels of the layer, right and up.")
      .property("rotation", &Animator::rotation, &Animator::setRotation)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Step, 1.0)
      .property("scale", &Animator::scale, &Animator::setScale)
      .meta(PhMeta::Step, 0.01)
      .property("anchor", &Animator::anchor, &Animator::setAnchor)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "What each turns and is scaled about: 0 to 1 across it, and from "
            "the line it is written on to the top of a capital letter.")
      .property("letterSpacing", &Animator::letterSpacing,
                &Animator::setLetterSpacing)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description, "Added between a letter and the next.")
      .property("opacity", &Animator::opacity, &Animator::setOpacity)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .property("recolor", &Animator::recolors, &Animator::setRecolors)
      .property("color", &Animator::color, &Animator::setColor)
      .meta(PhMeta::EditorVisibleWhen, "recolor")
      .meta(PhMeta::EditorVisibleEquals, true)
      .property("recolorOutline", &Animator::recolorsOutline,
                &Animator::setRecolorsOutline)
      .meta(
          PhMeta::Description,
          "If the text has an outline. Each Text Outline keeps its own colour.")
      .property("outlineColor", &Animator::outlineColor,
                &Animator::setOutlineColor)
      .meta(PhMeta::EditorVisibleWhen, "recolorOutline")
      .meta(PhMeta::EditorVisibleEquals, true)
      .property("drawn", &Animator::drawn, &Animator::setDrawn)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of each is drawn. At 0 there is nothing, at 0.6 its "
            "outline, and from there on what is inside comes.")
      .property("drawnFrom", &Animator::drawnFrom, &Animator::setDrawnFrom)
      .meta(PhMeta::Description,
            "Where the line around a letter begins to be drawn. One that "
            "leaves from the end runs off the way it was drawn.")
      .property("drawnWidth", &Animator::drawnWidth, &Animator::setDrawnWidth)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Of that line, if the text has no outline of its own: it is as the "
            "letter is, and gone once that is there. 0 goes by the font size.")
      .property("masked", &Animator::masked, &Animator::setMasked)
      .meta(PhMeta::Description,
            "Those that move are only seen within their place in the text, as "
            "if they came from behind its edges.")
      .property("wiggle", &Animator::wiggle, &Animator::setWiggle)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of it is by chance, and goes on changing: at 1 each goes "
            "to and fro about its place.")
      .property("wiggleSpeed", &Animator::wiggleSpeed,
                &Animator::setWiggleSpeed)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How many places each goes to in a second. At 0 only the phase "
            "moves them.")
      .property("wigglePhase", &Animator::wigglePhase,
                &Animator::setWigglePhase)
      .meta(PhMeta::Step, 0.1)
      .property("seed", &Animator::seed, &Animator::setSeed)
      .meta(PhMeta::Description,
            "Another one is another random order, and another wiggle.");
}