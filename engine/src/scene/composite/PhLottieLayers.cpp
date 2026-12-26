#include "scene/composite/PhLottieLayers.hpp"

#include "animation/PhAnimationValueAdapter.hpp"
#include "animation/PhLottieContents.hpp"
#include "animation/PhLottieValue.hpp"
#include "asset/PhOnlineAssetFiles.hpp"
#include "core/PhBase64.hpp"
#include "core/PhCodePoints.hpp"
#include "core/PhGradient.hpp"
#include "core/PhString.hpp"
#include "core/PhVectorDocument.hpp"
#include "font/PhFontFace.hpp"
#include "font/PhFontSystem.hpp"
#include "math/PhTween.hpp"
#include "os/PhFile.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhVectorShape2d.hpp"
#include "resource/font/PhFileFontResource.hpp"
#include "resource/font/PhSystemFontResource.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhBlurLayerComponent.hpp"
#include "scene/composite/components/PhGroupLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhShapeModifierLayerComponents.hpp"
#include "scene/composite/components/PhShapePartLayerComponents.hpp"
#include "scene/composite/components/PhTextAnimatorLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"
#include "scene/composite/components/PhTextPathLayerComponent.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <set>
#include <utility>

namespace {

using namespace PhVectorTransforms;
using Fill = PhShapeLayerComponent::Fill;
using Kind = PhShapeLayerComponent::Kind;
using Matte = PhGroupLayerComponent::MatteMode;
using Numbers = std::vector<double>;
using Value = PhLottieValue;

constexpr double kPi = std::numbers::pi;
constexpr double kDegrees = 180.0 / kPi;
// How far the way between two keys may be off where the file has none.
constexpr double kFine = 1e-3;
constexpr double kPixels = 0.05; // the same for places and degrees
// Compositions in compositions, and groups in groups.
constexpr int kMostNested = 32;
// Past so many it is made to take forever.
constexpr int kMostParts = 200'000;
// Numbers of all the paths that are written out frame by frame.
constexpr size_t kMostNumbers = 20'000'000;
constexpr double kMostFrames = 100'000.0;
// At how many moments it is looked whether something leaves the page.
constexpr int kMostLooks = 60;

template <typename Component> Component *add(PhLayer &layer) {
  auto made = std::make_shared<Component>();
  auto *raw = made.get();
  layer.addComponent(std::move(made));
  return raw;
}

// ── Time ─────────────────────────────────────────────────────────────────────

// Which frame of a composition is seen when: seconds are those of the whole.
class Clock {
public:
  Clock(double first, double rate)
      : _offset(-first / rate), _scale(1.0 / rate) {}
  // Of one in another. With `remap`, seconds in it by the frames around it.
  Clock(const Clock &around, double rate, double start, double stretch,
        const Value *remap)
      : _around(&around), _rate(rate), _start(start), _stretch(stretch),
        _remap(remap), _isSteady(!remap && around._isSteady && stretch > 0.0),
        _offset(around._offset + around._scale * start),
        _scale(around._scale * stretch) {}

  // Whether it goes on as the seconds do: then keys can be moved to it.
  bool isSteady() const { return _isSteady; }
  double secondsAt(double frame) const { return _offset + _scale * frame; }
  double frameAt(double seconds) const {
    if (_isSteady)
      return (seconds - _offset) / _scale;
    const double around = _around->frameAt(seconds);
    return _remap ? _remap->at(around, 0) * _rate
                  : (around - _start) / _stretch;
  }

private:
  const Clock *_around = nullptr;
  double _rate = 0.0, _start = 0.0, _stretch = 1.0;
  const Value *_remap = nullptr;
  bool _isSteady = true;
  double _offset, _scale;
};

// One number of a property of a layer, over time.
struct Channel {
  const Value *value = nullptr;
  size_t number = 0;
  double scale = 1.0, offset = 0.0; // the offset alone without a value
  const Clock *clock = nullptr;
  // Of the seconds, where it is not simply a number of the file.
  std::function<double(double)> other;

  bool moves() const { return other || (value && value->moves()); }
  double at(double seconds) const {
    if (other)
      return other(seconds);
    return value ? offset + scale * value->at(clock->frameAt(seconds), number)
                 : offset;
  }
};
using Channels = std::vector<Channel>;

Channel still(double number) {
  Channel made;
  made.offset = number;
  return made;
}
Channel by(std::function<double(double)> function) {
  Channel made;
  made.other = std::move(function);
  return made;
}

// The keys of a channel, as they are put one after the other.
class Row {
public:
  std::vector<PhKeyframe> keys;

  void begin(double time, double value) {
    if (keys.empty() || time > keys.back().time + 1e-9)
      keys.emplace_back(time, value, PhKeyInterp::Linear);
  }
  void go(PhKeyInterp how, double time, double value,
          const PhKeyEase &ease = {}) {
    keys.back().interp = how;
    keys.back().ease = ease;
    keys.emplace_back(time, value, PhKeyInterp::Linear);
  }
  void curve(double leaving, double time, double value, double arriving) {
    keys.back().interp = PhKeyInterp::Bezier;
    keys.back().outTangent = leaving;
    keys.emplace_back(time, value, PhKeyInterp::Linear);
    keys.back().inTangent = arriving;
  }
};

// The easing of a key for one of its numbers; nothing where it goes straight
// on.
std::optional<PhKeyEase> easeOf(const Value::Key &key, size_t number) {
  if (!key.isEased())
    return std::nullopt;
  PhKeyEase ease;
  ease.leave = key.leaves(number);
  ease.arrive = key.arrives(number);
  const auto isEven = [](const PhVector2f &at) {
    return std::abs(at.x() - at.y()) < 1e-4f;
  };
  if (isEven(ease.leave) && isEven(ease.arrive))
    return std::nullopt;
  return ease;
}

// What is left of an easing after `part` of its time, as one from there on.
// Nothing where the value is there already.
std::optional<PhKeyEase> restOf(const PhKeyEase &ease, double part) {
  const double x1 = std::clamp<double>(ease.leave.x(), 0.0, 1.0),
               x2 = std::clamp<double>(ease.arrive.x(), 0.0, 1.0);
  double low = 0.0, high = 1.0;
  for (int i = 0; i < 50; ++i) {
    const double s = (low + high) / 2.0, r = 1.0 - s;
    const double x = 3.0 * r * r * s * x1 + 3.0 * r * s * s * x2 + s * s * s;
    (x < part ? low : high) = s;
  }
  const double s = (low + high) / 2.0;
  const auto rest = [s](double b, double c) {
    // The curve cut in two at s: the second one.
    const auto mix = [s](double from, double to) {
      return from + (to - from) * s;
    };
    const double ab = mix(0.0, b), bc = mix(b, c), cd = mix(c, 1.0);
    const double abc = mix(ab, bc), bcd = mix(bc, cd);
    return std::array{mix(abc, bcd), bcd, cd};
  };
  const auto x = rest(x1, x2), y = rest(ease.leave.y(), ease.arrive.y());
  if (1.0 - x[0] < 1e-6 || std::abs(1.0 - y[0]) < 1e-6)
    return std::nullopt;
  const auto of = [](const std::array<double, 3> &at, size_t i) {
    return static_cast<float>((at[i] - at[0]) / (1.0 - at[0]));
  };
  PhKeyEase made = ease;
  made.leave = {of(x, 1), of(y, 1)};
  made.arrive = {of(x, 2), of(y, 2)};
  return made;
}

// ── What the file says ───────────────────────────────────────────────────────

struct Transform {
  const Value *place = nullptr;           // both numbers
  const Value *x = nullptr, *y = nullptr; // or each of its own
  const Value *anchor = nullptr, *scale = nullptr, *turn = nullptr;
  const Value *opacity = nullptr, *skew = nullptr, *axis = nullptr;
  bool faces = false; // the way it goes
  const Clock *clock = nullptr;

  bool isSkewed() const { return skew->moves() || skew->at(0.0, 0) != 0.0; }
  bool moves() const {
    return (place ? place->moves() : x->moves() || y->moves()) ||
           anchor->moves() || scale->moves() || turn->moves() || skew->moves();
  }
};

// From one place to another, that may move meanwhile.
struct Places {
  PhVectorTransform still = kIdentity;
  std::function<PhVectorTransform(double)> other; // of the frames, if so

  bool moves() const { return static_cast<bool>(other); }
  bool isNone() const { return !other && still == kIdentity; }
  PhVectorTransform at(double frame) const {
    return other ? other(frame) : still;
  }
};
// First the one and then the other.
Places chained(const Places &first, const Places &then) {
  if (!first.moves() && !then.moves())
    return {joined(first.still, then.still), nullptr};
  return {kIdentity, [first, then](double frame) {
            return joined(first.at(frame), then.at(frame));
          }};
}
Places opposite(const Places &of) {
  if (!of.moves())
    return {inverted(of.still).value_or(kIdentity), nullptr};
  return {kIdentity, [of](double frame) {
            return inverted(of.at(frame)).value_or(kIdentity);
          }};
}

struct Paint {
  bool isLine = false;
  Fill fill = Fill::Solid;
  const Value *color = nullptr, *opacity = nullptr;
  const Value *start = nullptr, *end = nullptr, *stops = nullptr;
  size_t stopCount = 0;
  // Radial: where it starts, in percent of the way from its middle to its rim,
  // and by how many degrees that is beside the way to its end.
  const Value *away = nullptr, *beside = nullptr;
  PhOutlines::Rule rule = PhOutlines::Rule::NonZero;
  const Value *width = nullptr;
  std::vector<const Value *> dashes;
  const Value *dashOffset = nullptr;
  int64_t cap = 1, join = 1;
  double miter = 4.0;
  // From where the paint is, which may be further out, to where a shape is.
  Places back;
};

struct Modifier {
  enum class Kind { Trim, Round, Offset, Repeat };
  Kind kind = Kind::Trim;
  const Value *start = nullptr, *end = nullptr, *offset = nullptr;
  bool inTurn = false; // one outline after the other
  const Value *amount = nullptr;
  int64_t join = 1;
  double miter = 4.0;
  const Value *copies = nullptr, *startOpacity = nullptr, *endOpacity = nullptr;
  Transform step;
  bool under = false;
  Places back; // as a paint has it
};

// The paints and modifiers for the shapes that come, those further down first.
struct State {
  std::vector<Paint> paints;
  std::vector<Modifier> modifiers;
  // From the group the shapes are in to the one their layers are, where the
  // group is no layer that moves as it does.
  Places baked;
};

struct Contour {
  enum class Kind { Path, Rectangle, Ellipse, Star, Polygon };
  Kind kind = Kind::Path;
  std::string name;
  const Value *path = nullptr;
  const Value *place = nullptr, *size = nullptr, *round = nullptr;
  const Value *points = nullptr, *turn = nullptr;
  const Value *outer = nullptr, *inner = nullptr;
  const Value *outerRound = nullptr, *innerRound = nullptr;
  bool isReversed = false;
  PhVectorTransform places = kIdentity;
  Places baked; // after those
  const Clock *clock = nullptr;

  bool isClosed() const { return kind != Kind::Path || path->isClosed(); }
  bool moves() const { return baked.moves() || changes(); }
  // By itself.
  bool changes() const {
    for (const Value *each : {path, place, size, round, points, turn, outer,
                              inner, outerRound, innerRound})
      if (each && each->moves())
        return true;
    return false;
  }
};

// What is around an outline, Y down.
struct Box {
  PhVector2f least, most;
  PhVector2f size() const { return most - least; }
  PhVector2f middle() const { return (least + most) * 0.5f; }
  void include(const PhVector2f &a, const PhVector2f &b) {
    least = {std::min(least.x(), a.x()), std::min(least.y(), a.y())};
    most = {std::max(most.x(), b.x()), std::max(most.y(), b.y())};
  }
};

void include(std::optional<Box> &all, const PhVector2f &a,
             const PhVector2f &b) {
  if (all)
    all->include(a, b);
  else
    all = Box{a, b};
}

// Where the places of a composition, a layer or a group are.
struct Place {
  PhLayer *in = nullptr;
  PhVector2f from{0.0f, 0.0f}; // its (0, 0) in that layer
};

// ── Outlines ─────────────────────────────────────────────────────────────────

void put(Numbers &points, double x, double y, double inX = 0.0,
         double inY = 0.0, double outX = 0.0, double outY = 0.0) {
  for (const double number : {x, y, inX, inY, outX, outY})
    points.push_back(number);
}

constexpr double kRound = 0.5522847498; // a quarter of a circle

// From the upper right corner on, clockwise as they are seen.
Numbers rectangle(double x, double y, double width, double height, double round,
                  bool isRounded) {
  const double left = x - width * 0.5, right = x + width * 0.5,
               top = y - height * 0.5, bottom = y + height * 0.5;
  Numbers points;
  if (!isRounded) {
    put(points, right, top);
    put(points, right, bottom);
    put(points, left, bottom);
    put(points, left, top);
    return points;
  }
  const double r =
      std::clamp(round, 0.0, std::min(std::abs(width), std::abs(height)) * 0.5);
  const double h = r * kRound;
  put(points, right, top + r, 0.0, -h);
  put(points, right, bottom - r, 0.0, 0.0, 0.0, h);
  put(points, right - r, bottom, h, 0.0);
  put(points, left + r, bottom, 0.0, 0.0, -h, 0.0);
  put(points, left, bottom - r, 0.0, h);
  put(points, left, top + r, 0.0, 0.0, 0.0, -h);
  put(points, left + r, top, -h, 0.0);
  put(points, right - r, top, 0.0, 0.0, h, 0.0);
  return points;
}

Numbers ellipse(double x, double y, double width, double height) {
  const double a = width * 0.5, b = height * 0.5, h = a * kRound,
               v = b * kRound;
  Numbers points;
  put(points, x, y - b, -h, 0.0, h, 0.0);
  put(points, x + a, y, 0.0, -v, 0.0, v);
  put(points, x, y + b, h, 0.0, -h, 0.0);
  put(points, x - a, y, 0.0, v, 0.0, -v);
  return points;
}

// Points around the middle, the first of them up. Between those of a star are
// others at the inner radius, and a count that is no whole number has one more
// that is only on its way out.
Numbers star(const Contour &of, double frame) {
  const bool isStar = of.kind == Contour::Kind::Star;
  double count = std::clamp(of.points->at(frame, 0), 0.0, 10000.0);
  if (!isStar)
    count = std::floor(count);
  if (!(count >= 1.0))
    return {};
  const double outer = of.outer->at(frame, 0),
               inner = isStar ? of.inner->at(frame, 0) : 0.0;
  const double outerRound = of.outerRound->at(frame, 0) * 0.01,
               innerRound = isStar ? of.innerRound->at(frame, 0) * 0.01 : 0.0;
  const double whole = std::floor(count), rest = count - whole;
  const double apart = 2.0 * kPi / count;
  struct Corner {
    double angle, radius, handle;
  };
  std::vector<Corner> corners;
  // How long a handle is for a radius that is as round as can be.
  const double reach = isStar ? 0.47829 / 0.28 / count : 0.25 * apart;
  double angle = -kPi * 0.5;
  if (!isStar) {
    for (int i = 0; i < static_cast<int>(count); ++i, angle += apart)
      corners.push_back({angle, outer, outer * outerRound * reach});
  } else {
    const auto in = [&](double part) {
      corners.push_back({angle, inner, inner * innerRound * reach * part});
    };
    if (rest > 1e-6) {
      angle += apart * 0.5 * (1.0 - rest);
      const double radius = inner + rest * (outer - inner);
      corners.push_back({angle, radius, outer * outerRound * reach * rest});
      angle += apart * 0.5 * rest;
    } else {
      corners.push_back({angle, outer, outer * outerRound * reach});
      angle += apart * 0.5;
    }
    in(1.0);
    const int others = static_cast<int>(whole) - (rest > 1e-6 ? 0 : 1);
    for (int i = 0; i < others; ++i) {
      angle += apart * 0.5;
      corners.push_back({angle, outer, outer * outerRound * reach});
      angle += apart * 0.5;
      in(1.0);
    }
  }
  const double turn = of.turn->at(frame, 0) / kDegrees;
  const double x = of.place->at(frame, 0), y = of.place->at(frame, 1);
  Numbers points;
  for (const Corner &corner : corners) {
    const double c = std::cos(corner.angle + turn),
                 s = std::sin(corner.angle + turn), h = corner.handle;
    put(points, x + corner.radius * c, y + corner.radius * s, s * h, -c * h,
        -s * h, c * h);
  }
  return points;
}

void move(Numbers &points, const PhVectorTransform &m) {
  if (m == kIdentity)
    return;
  for (size_t i = 0; i + 1 < points.size(); i += 2) {
    const double x = points[i], y = points[i + 1];
    const bool isPlace = i % Value::kPoint == 0;
    points[i] = m[0] * x + m[2] * y + (isPlace ? m[4] : 0.0f);
    points[i + 1] = m[1] * x + m[3] * y + (isPlace ? m[5] : 0.0f);
  }
}

// The other way around, from the same point on.
void reverse(Numbers &points) {
  const size_t count = points.size() / Value::kPoint;
  Numbers turned;
  turned.reserve(points.size());
  for (size_t i = 0; i < count; ++i) {
    const double *p = &points[(count - i) % count * Value::kPoint];
    put(turned, p[0], p[1], p[4], p[5], p[2], p[3]);
  }
  points = std::move(turned);
}

// `isBaked`: where its group is by then, and not only in the group.
Numbers pointsAt(const Contour &of, double frame, bool isBaked = true) {
  using Of = Contour::Kind;
  Numbers points;
  switch (of.kind) {
  case Of::Path:
    points = of.path->at(frame);
    break;
  case Of::Rectangle:
    points = rectangle(of.place->at(frame, 0), of.place->at(frame, 1),
                       of.size->at(frame, 0), of.size->at(frame, 1),
                       of.round->at(frame, 0),
                       of.round->moves() || of.round->at(0.0, 0) > 0.0);
    break;
  case Of::Ellipse:
    points = ellipse(of.place->at(frame, 0), of.place->at(frame, 1),
                     of.size->at(frame, 0), of.size->at(frame, 1));
    break;
  case Of::Star:
  case Of::Polygon:
    points = star(of, frame);
    break;
  }
  move(points, of.places);
  if (isBaked && !of.baked.isNone())
    move(points, of.baked.at(frame));
  if (of.isReversed)
    reverse(points);
  return points;
}

PhVectorPath pathOf(const Numbers &points, bool closed) {
  PhVectorPath path;
  const size_t count = points.size() / Value::kPoint;
  const auto at = [&](size_t i, size_t which) {
    const double *p = &points[i % count * Value::kPoint];
    const double x = p[0] + (which ? p[which * 2] : 0.0),
                 y = p[1] + (which ? p[which * 2 + 1] : 0.0);
    return PhVector2f(static_cast<float>(x), static_cast<float>(y));
  };
  if (count == 0)
    return path;
  path.moveTo(at(0, 0));
  for (size_t i = 0; i + (closed ? 0 : 1) < count; ++i)
    path.cubicTo(at(i, 2), at(i + 1, 1), at(i + 1, 0));
  if (closed)
    path.close();
  return path;
}

double lengthOf(const PhVectorPath &path) {
  double length = 0.0;
  for (const auto &line : path.lines(kIdentity, 0.05f))
    for (size_t i = 0; i + (line.closed ? 0 : 1) < line.points.size(); ++i)
      length +=
          (line.points[(i + 1) % line.points.size()] - line.points[i]).norm();
  return length;
}

// ── Letters ──────────────────────────────────────────────────────────────────

// As a text of the file is written: its lines end as they do there.
std::u32string lettersOf(const std::string &text, bool areCapitals) {
  std::u32string letters;
  char32_t before = 0;
  for (char32_t letter : phCodePoints(text)) {
    const bool isSecond = letter == U'\n' && before == U'\r';
    before = letter;
    if (letter == U'\r' || letter == U'\x03')
      letter = U'\n';
    if (letter == U'\t')
      letter = U' ';
    if (isSecond || (letter < 0x20 && letter != U'\n'))
      continue;
    letters += areCapitals ? phUpperCase(letter) : letter;
  }
  while (letters.ends_with(U'\n'))
    letters.pop_back();
  return letters;
}

// How many of it the font has not. `which` gets them, each once.
size_t missingIn(const PhFontFace &face, const std::u32string &letters,
                 std::set<char32_t> *which = nullptr) {
  size_t count = 0;
  for (const char32_t letter : letters)
    if (letter != U'\n' && !phIsSpace(letter) && !face.hasGlyph(letter)) {
      ++count;
      if (which)
        which->insert(letter);
    }
  return count;
}

// With a new line wherever one becomes wider than that: at a space, or else
// within the word. For a font size of 1. `known` has how wide the letters are
// that are not as in the font.
std::u32string wrapped(const std::u32string &letters, const PhFontFace &face,
                       const std::map<char32_t, double> &known, double width,
                       double spacing) {
  std::u32string all, line;
  double pen = 0.0;
  const auto wide = [&](char32_t before, char32_t letter) {
    if (const auto at = known.find(letter); at != known.end())
      return at->second + (before ? spacing : 0.0);
    return face.glyphMetrics(letter).advance +
           (before ? face.kerning(before, letter) + spacing : 0.0);
  };
  const auto put = [&](char32_t letter) {
    pen += wide(line.empty() ? 0 : line.back(), letter);
    line += letter;
  };
  for (const char32_t letter : letters) {
    if (letter == U'\n') {
      all += line + U'\n';
      line.clear();
      pen = 0.0;
      continue;
    }
    // Spaces go past the edge.
    if (!line.empty() && !phIsSpace(letter) &&
        pen + wide(line.back(), letter) > width + 1e-4) {
      size_t space = line.size();
      while (space > 0 && !phIsSpace(line[space - 1]))
        --space;
      const std::u32string rest = line.substr(space > 0 ? space : line.size());
      if (space > 0)
        line.resize(space - 1);
      all += line + U'\n';
      line.clear();
      pen = 0.0;
      for (const char32_t each : rest)
        put(each);
    }
    put(letter);
  }
  return all + line;
}

// ── The layers ───────────────────────────────────────────────────────────────

class Maker {
public:
  Maker(const PhArchive &file, const PhLottieLayers::How &how)
      : _file(file), _how(how) {}

  PhLottieLayers::Made make() {
    const auto number = [&](const char *name) {
      return _file[name].asDouble();
    };
    const double width = number("w"), height = number("h");
    _rate = number("fr");
    const double first = number("ip"), end = number("op");
    if (!(width > 0.0) || !(height > 0.0) || !(_rate > 0.0) || !(end > first) ||
        !std::isfinite(width * height * _rate * end) ||
        !(_how.size.x() > 0.0f) || !(_how.size.y() > 0.0f))
      return {};
    _length = (end - first) / _rate;
    const Clock &clock = _clocks.emplace_back(first, _rate);

    PhLayer around;
    const PhVector2f corner(-_how.pivot.x() * _how.size.x(),
                            (1.0f - _how.pivot.y()) * _how.size.y());
    const PhVector2f page(static_cast<float>(width),
                          static_cast<float>(height));
    const PhVector2f scale(_how.size.x() / page.x(), _how.size.y() / page.y());
    Place place{&around, corner};
    if ((scale - PhVector2f(1.0f, 1.0f)).norm() > 1e-4f) {
      PhLayer *all = layer(around, "Animation");
      all->setPosition(corner);
      all->setScale(scale);
      place = {all, {0.0f, 0.0f}};
      _held.insert(all);
    }
    _pages.push_back({&around, corner, _how.size});
    composition(_file["layers"], clock, place, 0);
    if (_made.isTooMuch)
      return failed();
    tidyAll(around);
    if (!hasPicture(around))
      return std::move(_made);
    show(0.0);
    fitAll(around);
    asOne(around);
    cutPages();
    opaque(around);
    timeline();
    markers(first);
    show(std::clamp(_how.at, 0.0, _length));
    while (around.childCount() > 0)
      _made.layers.push_back(around.takeChild(around.getChild(0)));
    if (_layers > PhShapeLayers::kMostLayers)
      return failed();
    return std::move(_made);
  }

private:
  PhLottieLayers::Made failed() {
    PhLottieLayers::Made none;
    none.isTooMuch = true;
    return none;
  }
  void note(const std::string &what) {
    if (std::ranges::find(_made.notes, what) == _made.notes.end())
      _made.notes.push_back(what);
  }
  // False once there is too much of it.
  bool spend() {
    if (--_left < 0)
      _made.isTooMuch = true;
    return !_made.isTooMuch;
  }

  // ── Values ─────────────────────────────────────────────────────────────

  // What stands there, or what the slot of its name has.
  PhArchive openOr(const PhArchive &property) {
    const PhArchive &slot = property["sid"];
    if (!slot.isString())
      return property;
    const std::string name = slot.asString();
    if (const auto given = _how.values.find(name);
        given != _how.values.end() && given->second.isValid() &&
        !given->second.isNull() && !given->second.isString())
      return PhArchive::object({{"k", PhArchive::fromVariant(given->second)}});
    return unsetOr(property);
  }
  PhArchive unsetOr(const PhArchive &property) {
    const std::string name = property["sid"].asString();
    if (const PhArchive &themed = _how.theme[name]["p"]; themed.isObject())
      return themed;
    const PhArchive &own = _file["slots"][name]["p"];
    return own.isObject() ? own : property;
  }
  // The same of a gradient, whose slot has the number of its stops too.
  PhArchive gradientOr(const PhArchive &gradient) {
    PhArchive made = gradient;
    for (const PhArchive *named : {&gradient, &gradient["k"]}) {
      const PhArchive &name = (*named)["sid"];
      if (!name.isString())
        continue;
      if (const auto given = _how.values.find(name.asString());
          given != _how.values.end())
        if (PhArchive set = PhLottieContents::gradientOf(given->second);
            !set.isNull())
          return set;
      if (PhArchive other = unsetOr(*named); other["k"].isObject())
        made = std::move(other);
      break;
    }
    if (made["k"].isObject())
      made["k"].remove("sid"); // it is looked up by now
    return made;
  }
  const Value *keep(Value value) {
    return &_values.emplace_back(std::move(value));
  }
  const Value *value(const PhArchive &property, size_t count,
                     double otherwise = 0.0) {
    if (property.isNull())
      return keep(Value(Numbers(count, otherwise)));
    if (property["x"].isString())
      note("What an expression does is left out.");
    if (property["sid"].isString())
      return keep(Value::of(openOr(property), count, otherwise));
    return keep(Value::of(property, count, otherwise));
  }

  Channel of(const Value *value, const Clock *clock, size_t number = 0,
             double scale = 1.0, double offset = 0.0) const {
    Channel made;
    made.value = value;
    made.number = number;
    made.scale = scale;
    made.offset = offset;
    made.clock = clock;
    return made;
  }

  Transform transform(const PhArchive &from, const Clock &clock,
                      bool faces = false) {
    Transform made;
    made.clock = &clock;
    if (const PhArchive &place = from["p"]; place["x"].isObject()) {
      made.x = value(place["x"], 1);
      made.y = value(place["y"], 1);
    } else {
      made.place = value(place, 2);
    }
    made.anchor = value(from["a"], 2);
    made.scale = value(from["s"], 2, 100.0);
    made.turn = value(from[from.has("rz") ? "rz" : "r"], 1);
    made.opacity = value(from["o"], 1, 100.0);
    made.skew = value(from["sk"], 1);
    made.axis = value(from["sa"], 1);
    made.faces = faces && made.place && made.place->moves();
    for (const char *name : {"rx", "ry", "or"})
      if (from.has(name)) {
        const Value *turn = value(from[name], 3);
        if (turn->moves() || std::ranges::any_of(turn->at(0.0), [](double at) {
              return at != 0.0;
            }))
          note("What is turned in 3D is flat.");
      }
    return made;
  }

  // Skewed is turned, stretched and turned back, by angles and a stretch that
  // change evenly with it.
  struct Skew {
    double outer, inner, stretch; // degrees, as they are in the file
  };
  static Skew skewOf(const Transform &of, double frame) {
    const double angle =
        std::clamp(std::remainder(of.skew->at(frame, 0), 180.0), -89.9, 89.9);
    const double k = std::tan(-angle / kDegrees),
                 along = 0.5 * std::atan2(2.0, k) * kDegrees,
                 axis = -of.axis->at(frame, 0);
    return {axis + along, -(90.0 - along) - axis,
            (k + std::sqrt(k * k + 4.0)) * 0.5};
  }

  // Places in a group to those around it, both as the file has them.
  static PhVectorTransform placesOf(const Transform &of, double frame) {
    const auto f = [](double number) { return static_cast<float>(number); };
    const PhVector2f none(0.0f, 0.0f);
    const PhVector2f anchor(f(of.anchor->at(frame, 0)),
                            f(of.anchor->at(frame, 1)));
    const PhVector2f to(
        f(of.place ? of.place->at(frame, 0) : of.x->at(frame, 0)),
        f(of.place ? of.place->at(frame, 1) : of.y->at(frame, 0)));
    const PhVector2f scale(f(of.scale->at(frame, 0) * 0.01),
                           f(of.scale->at(frame, 1) * 0.01));
    const double turn = of.turn->at(frame, 0);
    if (!of.isSkewed())
      return placing(anchor, to, f(turn), scale);
    const Skew skew = skewOf(of, frame);
    return joined(placing(anchor, none, f(skew.inner), scale),
                  placing(none, to, f(turn + skew.outer),
                          {f(skew.stretch), f(1.0 / skew.stretch)}));
  }

  // ── Keys ───────────────────────────────────────────────────────────────

  struct Track {
    PhObject *object = nullptr;
    PhLayer *layer = nullptr; // it is, or is on
    PhAnimationClip clip;
  };
  PhAnimationClip &clipOf(PhObject &object) {
    const auto [at, isNew] = _trackOf.try_emplace(&object, _tracks.size());
    if (isNew) {
      Track &track = _tracks.emplace_back();
      track.object = &object;
      track.layer = dynamic_cast<PhLayer *>(&object);
      if (auto *component = dynamic_cast<PhLayerComponent *>(&object))
        track.layer = component->layer();
    }
    return _tracks[at->second].clip;
  }
  bool hasKeys(PhObject &object, const char *property) {
    const auto at = _trackOf.find(&object);
    return at != _trackOf.end() &&
           _tracks[at->second].clip.findTrack(property) != nullptr;
  }

  static std::string typeOf(const PhObject &object, const char *property) {
    const PhPropertyInfo *info =
        object.typeInfo()->resolveProperty(property, nullptr, nullptr);
    return info && info->type() ? info->type()->name() : std::string();
  }

  // Lets a property be what the channels say, by keys where that changes.
  void drive(PhObject &object, const char *property, const Channels &channels,
             double fine = kFine) {
    const std::string type = typeOf(object, property);
    const PhAnimationValueAdapter *adapter =
        PhAnimationAdapterRegistry::find(type);
    if (!adapter)
      adapter = PhAnimationAdapterRegistry::scalarFallback();
    std::vector<PhAnimationChannel> all;
    Numbers first;
    bool moves = false;
    for (const Channel &channel : channels) {
      PhAnimationChannel &made = all.emplace_back();
      made.setKeys(keysOf(channel, fine));
      first.push_back(made.keys().front().value);
      moves |= made.keyCount() > 1;
    }
    object.setProperty(property, adapter->compose(first));
    if (moves)
      clipOf(object).track(property, type).setChannels(std::move(all));
  }

  std::vector<PhKeyframe> keysOf(const Channel &channel, double fine) {
    const auto at = [&](double seconds) { return channel.at(seconds); };
    const auto one = [](double value) {
      return std::vector{PhKeyframe(0.0, value, PhKeyInterp::Linear)};
    };
    if (!channel.moves())
      return one(at(0.0));
    Row row;
    if (channel.other || !channel.clock->isSteady()) {
      row.begin(0.0, at(0.0));
      fit(at, 0.0, _length, fine, row, 0);
    } else {
      const auto &keys = channel.value->keys();
      const auto when = [&](size_t key) {
        return channel.clock->secondsAt(keys[key].at);
      };
      const auto what = [&](size_t key) {
        const Numbers &numbers = keys[key].numbers;
        return channel.offset + channel.scale * (channel.number < numbers.size()
                                                     ? numbers[channel.number]
                                                     : 0.0);
      };
      // From the one it is on the way from at the start on.
      size_t first = 0;
      while (first + 1 < keys.size() && when(first + 1) <= 1e-9)
        ++first;
      row.begin(std::max(when(first), 0.0),
                when(first) < 0.0 ? at(0.0) : what(first));
      for (size_t i = first; i + 1 < keys.size(); ++i) {
        const double from = when(i), to = when(i + 1);
        if (from >= _length)
          break;
        const Value::Key &key = keys[i];
        if (key.holds || key.numbers.size() != keys[i + 1].numbers.size()) {
          row.go(PhKeyInterp::Constant, to, what(i + 1));
        } else if (channel.value->goesAlongACurve(i)) {
          // Its end may be long after that of the whole.
          fit(at, std::max(from, 0.0), std::min(to, _length), fine, row, 0);
        } else {
          auto ease = easeOf(key, channel.number);
          if (ease && from < 0.0)
            ease = restOf(*ease, -from / (to - from));
          row.go(ease ? PhKeyInterp::Handles : PhKeyInterp::Linear, to,
                 what(i + 1), ease.value_or(PhKeyEase()));
        }
      }
    }
    const auto [least, most] =
        std::ranges::minmax(row.keys, {}, &PhKeyframe::value);
    const bool isStraight =
        std::ranges::none_of(row.keys, [](const PhKeyframe &key) {
          return key.interp == PhKeyInterp::Bezier &&
                 (std::abs(key.inTangent) > 1e-6 ||
                  std::abs(key.outTangent) > 1e-6);
        });
    if (most.value - least.value < 1e-7 && isStraight)
      return one(row.keys.front().value);
    return thinned(
        std::move(row.keys), [fine](const PhKeyframe &a, const PhKeyframe &b,
                                    const PhKeyframe &key, double part) {
          return std::abs(a.value + (b.value - a.value) * part - key.value) <=
                 fine * 0.02;
        });
  }

  // Without the keys that lie on the straight way between others: many files
  // have one on every frame.
  template <typename IsBetween>
  static std::vector<PhKeyframe> thinned(std::vector<PhKeyframe> keys,
                                         const IsBetween &isBetween) {
    std::vector<PhKeyframe> left;
    for (size_t a = 0; a < keys.size();) {
      left.push_back(keys[a]);
      size_t b = a + 1;
      const auto reaches = [&](size_t to) {
        if (keys[to - 1].interp != PhKeyInterp::Linear || to - a > 256)
          return false;
        const double length = keys[to].time - keys[a].time;
        for (size_t i = a + 1; i < to; ++i)
          if (!isBetween(keys[a], keys[to], keys[i],
                         (keys[i].time - keys[a].time) / length))
            return false;
        return true;
      };
      if (keys[a].interp == PhKeyInterp::Linear)
        while (b + 1 < keys.size() && reaches(b + 1))
          ++b;
      // The same again, held as before.
      if (keys[a].interp == PhKeyInterp::Constant)
        while (
            b < keys.size() &&
            (keys[b].interp == PhKeyInterp::Constant || b + 1 == keys.size()) &&
            isBetween(keys[a], keys[a], keys[b], 0.0))
          ++b;
      a = b;
    }
    return left;
  }

  // As few keys as it takes, from the last one to `to`. They lie on frames.
  template <typename At>
  void fit(const At &at, double from, double to, double fine, Row &row,
           int depth) {
    const double frame = 1.0 / _rate, length = to - from;
    if (!(length > 0.0))
      return;
    const double a = row.keys.back().value, b = at(to);
    if (length <= frame * 1.001 || depth > 40) {
      // What jumps stays until then.
      const double middle = at(from + length * 0.5);
      const bool jumps =
          std::abs(b - a) > fine && std::abs(middle - a) < fine * 0.01;
      row.go(jumps ? PhKeyInterp::Constant : PhKeyInterp::Linear, to, b);
      return;
    }
    const double step = std::min(length, frame) * 1e-3;
    const double leaving =
        (-3.0 * at(from) + 4.0 * at(from + step) - at(from + 2.0 * step)) /
        (2.0 * step);
    const double arriving =
        (3.0 * at(to) - 4.0 * at(to - step) + at(to - 2.0 * step)) /
        (2.0 * step);
    const int looks = static_cast<int>(
        std::clamp(std::ceil(length / frame) * 2.0, 8.0, 400.0));
    bool isClose = std::isfinite(leaving) && std::isfinite(arriving);
    for (int i = 1; i < looks && isClose; ++i) {
      const double t = static_cast<double>(i) / looks, t2 = t * t, t3 = t2 * t;
      const double here = (2.0 * t3 - 3.0 * t2 + 1.0) * a +
                          (t3 - 2.0 * t2 + t) * length * leaving +
                          (-2.0 * t3 + 3.0 * t2) * b +
                          (t3 - t2) * length * arriving;
      isClose = std::abs(here - at(from + t * length)) <= fine;
    }
    if (isClose) {
      row.curve(leaving, to, b, arriving);
      return;
    }
    double middle = std::round((from + to) * 0.5 * _rate) / _rate;
    if (middle <= from + 1e-9 || middle >= to - 1e-9)
      middle = (from + to) * 0.5;
    fit(at, from, middle, fine, row, depth + 1);
    fit(at, middle, to, fine, row, depth + 1);
  }

  // A path or a gradient, all of it in each key.
  void setWhole(PhObject &object, const char *property,
                std::vector<PhKeyframe> keys) {
    const std::string type = typeOf(object, property);
    const PhAnimationValueAdapter *adapter =
        PhAnimationAdapterRegistry::find(type);
    if (!adapter || keys.empty())
      return;
    const auto &first = keys.front().numbers.values();
    object.setProperty(property,
                       adapter->compose(Numbers(first.begin(), first.end())));
    const bool isStill = std::ranges::all_of(keys, [&](const PhKeyframe &key) {
      return key.numbers.values() == first;
    });
    if (isStill)
      return;
    PhAnimationChannel channel;
    channel.setKeys(std::move(keys));
    clipOf(object).track(property, type).setChannels({std::move(channel)});
  }
  static PhKeyframe wholeKey(double time, const Numbers &numbers) {
    PhKeyframe key(time, 0.0, PhKeyInterp::Linear);
    std::vector<float> values(numbers.size());
    std::ranges::transform(numbers, values.begin(), [](double number) {
      return static_cast<float>(number);
    });
    key.numbers = PhKeyNumbers(std::move(values));
    return key;
  }

  // By the keys it has in the file. `made` makes of the numbers there those of
  // the property.
  template <typename Of>
  std::vector<PhKeyframe> wholeKeys(const Value &value, const Clock &clock,
                                    const Of &made) {
    const auto &keys = value.keys();
    if (keys.empty())
      return {wholeKey(0.0, made(value.at(0.0)))};
    const auto when = [&](size_t i) { return clock.secondsAt(keys[i].at); };
    size_t first = 0;
    while (first + 1 < keys.size() && when(first + 1) <= 1e-9)
      ++first;
    std::vector<PhKeyframe> all{
        wholeKey(std::max(when(first), 0.0),
                 made(value.at(std::max(keys[first].at, clock.frameAt(0.0)))))};
    for (size_t i = first; i + 1 < keys.size(); ++i) {
      const double from = when(i), to = when(i + 1);
      if (from >= _length)
        break;
      PhKeyframe &last = all.back();
      auto ease = easeOf(keys[i], 0);
      if (ease && from < 0.0)
        ease = restOf(*ease, -from / (to - from));
      last.interp = keys[i].holds ? PhKeyInterp::Constant
                    : ease        ? PhKeyInterp::Handles
                                  : PhKeyInterp::Linear;
      last.ease = keys[i].holds ? PhKeyEase() : ease.value_or(PhKeyEase());
      all.push_back(wholeKey(to, made(keys[i + 1].numbers)));
    }
    return thinned(std::move(all), [](const PhKeyframe &a, const PhKeyframe &b,
                                      const PhKeyframe &key, double part) {
      const auto &from = a.numbers.values(), &to = b.numbers.values(),
                 &at = key.numbers.values();
      if (from.size() != to.size() || from.size() != at.size())
        return false;
      for (size_t i = 0; i < at.size(); ++i)
        if (std::abs(from[i] + (to[i] - from[i]) * part - at[i]) > 2e-5)
          return false;
      return true;
    });
  }
  // Frame by frame, without those that lie on the way between others.
  template <typename At>
  std::vector<PhKeyframe> sampledKeys(const At &at, double fine) {
    const double count =
        std::clamp(std::ceil(_length * _rate - 1e-6), 1.0, kMostFrames);
    std::vector<Numbers> all;
    for (double i = 0.0; i <= count; ++i) {
      all.push_back(at(std::min(i / _rate, _length)));
      _numbers += all.back().size();
      if (_numbers > kMostNumbers) {
        _made.isTooMuch = true;
        return {};
      }
    }
    const auto isBetween = [&](size_t a, size_t b) {
      if (all[a].size() != all[b].size())
        return false;
      for (size_t i = a + 1; i < b; ++i) {
        if (all[i].size() != all[a].size())
          return false;
        const double part = static_cast<double>(i - a) / (b - a);
        for (size_t n = 0; n < all[i].size(); ++n)
          if (std::abs(all[a][n] + (all[b][n] - all[a][n]) * part - all[i][n]) >
              fine)
            return false;
      }
      return true;
    };
    std::vector<PhKeyframe> keys{wholeKey(0.0, all.front())};
    for (size_t a = 0; a + 1 < all.size();) {
      size_t b = a + 1;
      while (b + 1 < all.size() && b - a < 64 && isBetween(a, b + 1))
        ++b;
      if (all[a].size() != all[b].size())
        keys.back().interp = PhKeyInterp::Constant;
      keys.push_back(
          wholeKey(std::min(static_cast<double>(b) / _rate, _length), all[b]));
      a = b;
    }
    // Still for a while at the start, or to the end.
    return keys;
  }

  // ── Layers ─────────────────────────────────────────────────────────────

  PhLayer *layer(PhLayer &in, const std::string &name) {
    if (++_layers > PhShapeLayers::kMostLayers * 2)
      _made.isTooMuch = true;
    return in.createChild(name);
  }
  static std::string nameOf(const PhArchive &of, const char *otherwise) {
    const std::string name = of.value("nm", "");
    return name.empty() ? otherwise : name;
  }

  // Layers for what moves a layer or a group: the first of them, and the places
  // in the last.
  struct Moved {
    PhLayer *layer = nullptr;
    Place within;
  };
  Moved moved(const Transform &by, const Place &in, const std::string &name) {
    PhLayer *made = layer(*in.in, name);
    const Clock *clock = by.clock;
    drive(*made, "position",
          {by.place ? of(by.place, clock, 0, 1.0, in.from.x())
                    : of(by.x, clock, 0, 1.0, in.from.x()),
           by.place ? of(by.place, clock, 1, -1.0, in.from.y())
                    : of(by.y, clock, 0, -1.0, in.from.y())},
          kPixels);
    const Channels scale{of(by.scale, clock, 0, 0.01),
                         of(by.scale, clock, 1, 0.01)};
    PhLayer *last = made;
    if (!by.isSkewed() && !by.faces) {
      drive(*made, "rotation", {of(by.turn, clock, 0, -1.0)}, kPixels);
    } else {
      const auto facing = by.faces ? facingOf(by) : nullptr;
      const bool isSkewed = by.isSkewed();
      const auto outer = [by, clock, facing, isSkewed](double seconds) {
        const double frame = clock->frameAt(seconds);
        return -(by.turn->at(frame, 0) + (facing ? facing(seconds) : 0.0) +
                 (isSkewed ? skewOf(by, frame).outer : 0.0));
      };
      drive(*made, "rotation", {Maker::by(outer, by.moves())}, kPixels);
    }
    if (!by.isSkewed()) {
      drive(*made, "scale", scale);
    } else {
      const bool moves = by.skew->moves() || by.axis->moves();
      drive(*made, "scale",
            {Maker::by(
                 [by, clock](double seconds) {
                   return skewOf(by, clock->frameAt(seconds)).stretch;
                 },
                 moves),
             Maker::by(
                 [by, clock](double seconds) {
                   return 1.0 / skewOf(by, clock->frameAt(seconds)).stretch;
                 },
                 moves)});
      last = layer(*made, "Skew");
      _held.insert(made);
      _held.insert(last);
      drive(*last, "rotation",
            {Maker::by(
                [by, clock](double seconds) {
                  return -skewOf(by, clock->frameAt(seconds)).inner;
                },
                moves)},
            kPixels);
      drive(*last, "scale", scale);
    }
    if (!by.anchor->moves())
      return {made,
              {last,
               {static_cast<float>(-by.anchor->at(0.0, 0)),
                static_cast<float>(by.anchor->at(0.0, 1))}}};
    PhLayer *anchor = layer(*last, "Anchor");
    _held.insert(last);
    drive(*anchor, "position",
          {of(by.anchor, clock, 0, -1.0), of(by.anchor, clock, 1, 1.0)},
          kPixels);
    return {made, {anchor, {0.0f, 0.0f}}};
  }
  static Channel by(std::function<double(double)> function, bool moves) {
    return moves ? ::by(std::move(function)) : still(function(0.0));
  }

  // Which way it goes, in degrees, without a jump where that passes 180.
  std::function<double(double)> facingOf(const Transform &by) const {
    const Clock *clock = by.clock;
    const Value *place = by.place;
    const double count =
        std::clamp(std::ceil(_length * _rate * 4.0), 1.0, kMostFrames);
    auto all = std::make_shared<Numbers>();
    for (double i = 0.0; i <= count; ++i) {
      const double now =
          place->direction(clock->frameAt(_length * i / count)) * kDegrees;
      all->push_back(all->empty()
                         ? now
                         : all->back() +
                               std::remainder(now - all->back(), 360.0));
    }
    const double step = _length / count;
    return [clock, place, all, step](double seconds) {
      const double now = place->direction(clock->frameAt(seconds)) * kDegrees;
      const auto at = static_cast<size_t>(
          std::clamp(std::round(seconds / step), 0.0, double(all->size() - 1)));
      return (*all)[at] + std::remainder(now - (*all)[at], 360.0);
    };
  }

  static PhGroupLayerComponent *group(PhLayer &layer) {
    if (auto *there = layer.getComponent<PhGroupLayerComponent>())
      return there;
    return add<PhGroupLayerComponent>(layer);
  }
  void cut(PhLayer &layer, PhLayer &by, Matte mode) {
    auto *how = group(layer);
    how->setMatte(PhRef<PhLayer>(&by));
    how->setMatteMode(mode);
    _held.insert(&layer);
    _held.insert(&by);
  }

  // ── Compositions ───────────────────────────────────────────────────────

  struct Item {
    const PhArchive *from = nullptr;
    Transform by;
    std::vector<size_t> chain; // what moves it, outermost first, and itself
    bool isMatte = false;
  };

  void composition(const PhArchive &list, const Clock &clock,
                   const Place &place, int depth) {
    if (!list.isArray() || depth > kMostNested)
      return;
    std::vector<Item> items;
    std::map<int64_t, size_t> byIndex;
    for (const PhArchive &from : list.elements()) {
      if (!spend())
        return;
      Item &item = items.emplace_back();
      item.from = &from;
      item.by = transform(from["ks"], clock, from["ao"].asInt() != 0);
      item.isMatte = from["td"].asInt() != 0;
      if (from["ind"].isNumber())
        byIndex.try_emplace(from["ind"].asInt(), items.size() - 1);
    }
    for (size_t i = 0; i < items.size(); ++i) {
      auto &chain = items[i].chain;
      chain.push_back(i);
      for (const PhArchive *at = &(*items[i].from)["parent"]; at->isNumber();) {
        const auto parent = byIndex.find(at->asInt());
        if (parent == byIndex.end() ||
            std::ranges::find(chain, parent->second) != chain.end())
          break;
        chain.push_back(parent->second);
        at = &(*items[parent->second].from)["parent"];
      }
      std::ranges::reverse(chain);
    }

    // From the lowest up. What moves the last one stays open for the next.
    struct Open {
      size_t item;
      Moved moved;
    };
    std::vector<Open> open;
    std::vector<size_t> seen;
    for (size_t i = items.size(); i-- > 0;)
      if (!items[i].isMatte && isDrawn(items[i]))
        seen.push_back(i);
    for (size_t at = 0; at < seen.size() && !_made.isTooMuch; ++at) {
      const Item &item = items[seen[at]];
      if (const auto matte = matteOf(items, seen[at])) {
        open.clear();
        const std::string name = nameOf(*item.from, "Layer");
        PhLayer *both = layer(*place.in, name);
        const Place within{both, place.from};
        both->setPosition({0.0f, 0.0f});
        alone(items, seen[at], within, clock, depth, both);
        PhLayer *shape = layer(*both, "Matte");
        shape->setPosition({0.0f, 0.0f});
        alone(items, *matte, {shape, place.from}, clock, depth, nullptr);
        constexpr Matte kModes[]{Matte::Alpha, Matte::InvertedAlpha,
                                 Matte::Luma, Matte::InvertedLuma};
        cut(*both, *shape,
            kModes[std::clamp<int64_t>((*item.from)["tt"].asInt() - 1, 0, 3)]);
        continue;
      }
      size_t same = 0;
      while (same < open.size() && same < item.chain.size() &&
             open[same].item == item.chain[same])
        ++same;
      open.resize(same);
      const bool wasOpen = same == item.chain.size();
      for (; same < item.chain.size(); ++same) {
        const Item &mover = items[item.chain[same]];
        open.push_back(
            {item.chain[same],
             moved(mover.by, open.empty() ? place : open.back().moved.within,
                   nameOf(*mover.from, "Layer"))});
      }
      // It is in itself what moves others: what it shows is a layer of its own,
      // for its opacity and its time are not theirs.
      const bool isShared =
          wasOpen || (at + 1 < seen.size() && !matteOf(items, seen[at + 1]) &&
                      std::ranges::find(items[seen[at + 1]].chain, seen[at]) !=
                          items[seen[at + 1]].chain.end());
      Moved own = open.back().moved;
      if (isShared) {
        PhLayer *shown = layer(*own.within.in, nameOf(*item.from, "Layer"));
        shown->setPosition({0.0f, 0.0f});
        own = {shown, {shown, own.within.from}};
      } else {
        open.pop_back();
      }
      content(item, own, clock, depth, own.layer);
    }
  }

  // With layers of its own for all that moves it.
  void alone(const std::vector<Item> &items, size_t index, Place place,
             const Clock &clock, int depth, PhLayer *blended) {
    const Item &item = items[index];
    Moved own;
    for (const size_t each : item.chain) {
      own = moved(items[each].by, place, nameOf(*items[each].from, "Layer"));
      place = own.within;
    }
    if (isDrawn(item))
      content(item, own, clock, depth, blended ? blended : own.layer);
  }

  std::optional<size_t> matteOf(const std::vector<Item> &items,
                                size_t index) const {
    const PhArchive &from = *items[index].from;
    if (const int64_t mode = from["tt"].asInt(); mode < 1 || mode > 4)
      return std::nullopt;
    if (from["tp"].isNumber())
      for (size_t i = 0; i < items.size(); ++i)
        if (i != index &&
            (*items[i].from)["ind"].asInt(-1) == from["tp"].asInt())
          return i;
    if (from["tp"].isNumber() || index == 0)
      return std::nullopt;
    return index - 1;
  }

  bool isDrawn(const Item &item) {
    const PhArchive &from = *item.from;
    if (from["hd"].asBool())
      return false;
    switch (from["ty"].asInt(-1)) {
    case 0:
    case 1:
    case 4:
    case 5:
      return true;
    case 2:
      note("Pictures are left out.");
      return false;
    case 6:
      note("Sounds are left out.");
      return false;
    default:
      return false;
    }
  }

  void content(const Item &item, const Moved &own, const Clock &clock,
               int depth, PhLayer *blended) {
    const PhArchive &from = *item.from;
    PhLayer &shown = *own.layer;
    const Clock *const before = std::exchange(_now, &clock);
    drive(shown, "opacity", {of(item.by.opacity, &clock, 0, 0.01)});
    during(shown, clock, from["ip"].asDouble(0.0),
           from["op"].asDouble(std::numeric_limits<double>::infinity()));
    if (const int64_t mode = from["bm"].asInt(); mode > 0 && mode <= 17) {
      group(*blended)->setBlendMode(
          static_cast<PhGroupLayerComponent::BlendMode>(mode));
      _held.insert(blended);
    }

    // The masks are where the content is, each around all before it.
    std::vector<const PhArchive *> masks;
    for (const PhArchive &mask : from["masksProperties"].elements())
      if (mask.value("mode", "a") != "n")
        masks.push_back(&mask);
    const int64_t kind = from["ty"].asInt();
    Place within = own.within;
    if (!masks.empty()) {
      const auto steps = maskSteps(masks);
      for (size_t i = steps.size(); i-- > 0;) {
        PhLayer *cutOut = within.in;
        const bool isSame = i + 1 == steps.size() && cutOut == &shown;
        if (!isSame) {
          cutOut = layer(*within.in, "Masked");
          cutOut->setPosition({0.0f, 0.0f});
        }
        PhLayer *by = layer(*cutOut, "Mask");
        by->setPosition({0.0f, 0.0f});
        const bool wasMatte = std::exchange(_isMatte, true);
        for (const PhArchive *mask : steps[i].masks)
          maskShape(*mask, {by, within.from}, clock);
        _isMatte = wasMatte;
        cut(*cutOut, *by, steps[i].mode);
        within = {cutOut, within.from};
      }
      PhLayer *inner = layer(*within.in, nameOf(from, "Layer"));
      inner->setPosition({0.0f, 0.0f});
      within = {inner, within.from};
    }

    if (kind == 4) {
      shapes(from["shapes"], {}, within, clock, 0);
    } else if (kind == 1) {
      solid(from, within);
    } else if (kind == 5) {
      texts(from, within, clock);
    } else {
      precomposed(from, within, clock, depth);
    }
    effects(from["ef"], shown, clock);
    _now = before;
  }

  void solid(const PhArchive &from, const Place &within) {
    const float width = static_cast<float>(from["sw"].asDouble()),
                height = static_cast<float>(from["sh"].asDouble());
    PhLayer *made = layer(*within.in, nameOf(from, "Solid"));
    made->setSize({width, height});
    made->setPosition(within.from + PhVector2f(width * 0.5f, height * -0.5f));
    PhShapeLayerComponent *shape = shapeOn(*made, Kind::Rectangle);
    shape->setFill(Fill::Solid);
    std::string name = from.value("sc", "#000000");
    if (!name.empty() && name.front() == '#')
      name.erase(0, 1);
    unsigned long color = std::strtoul(name.c_str(), nullptr, 16);
    if (name.size() > 6)
      color >>= 8;
    const auto part = [&](int shift) {
      return static_cast<float>((color >> shift) & 0xff) / 255.0f;
    };
    shape->setFillColor(tinted({part(16), part(8), part(0), 1.0f}));
  }

  void precomposed(const PhArchive &from, const Place &within,
                   const Clock &clock, int depth) {
    const PhArchive &id = from["refId"];
    const PhArchive *asset = nullptr;
    for (const PhArchive &each : _file["assets"].elements())
      if (each["id"] == id && each["layers"].isArray())
        asset = &each;
    if (!asset || std::ranges::find(_inside, asset) != _inside.end())
      return;
    const Value *remap = nullptr;
    if (from["tm"].isObject())
      remap = value(from["tm"], 1);
    const double stretch = from["sr"].asDouble(1.0);
    const Clock &own =
        _clocks.emplace_back(clock, _rate, from["st"].asDouble(),
                             stretch != 0.0 ? stretch : 1.0, remap);
    const PhVector2f size(static_cast<float>(from["w"].asDouble()),
                          static_cast<float>(from["h"].asDouble()));
    if (size.x() > 0.0f && size.y() > 0.0f) {
      _pages.push_back({within.in, within.from, size});
      _held.insert(within.in);
    }
    _inside.push_back(asset);
    composition((*asset)["layers"], own, within, depth + 1);
    _inside.pop_back();
  }

  // ── Texts ──────────────────────────────────────────────────────────────

  struct Font {
    std::shared_ptr<PhFontResource> resource;
    std::shared_ptr<const PhFontFace> face;
    std::string name; // for a person
    int weight = 400;
  };

  static Font opened(std::shared_ptr<PhFontResource> resource,
                     std::string name) {
    resource->load();
    auto face = resource->face();
    if (!face->isReady())
      return {};
    return {std::move(resource), std::move(face), std::move(name)};
  }
  Font installed(const PhFontFaceInfo &info) {
    const std::string name =
        info.style.empty() ? info.family : info.family + " " + info.style;
    const auto [at, isNew] = _installed.try_emplace(name);
    if (isNew) {
      auto resource = std::make_shared<PhSystemFontResource>();
      resource->setFamily(info.family);
      resource->setStyle(info.style);
      at->second = opened(std::move(resource), name);
      at->second.weight = info.weight;
    }
    return at->second;
  }
  // One that came with the file: in it, or beside it.
  Font broughtAlong(const PhArchive &listed, const std::string &name) const {
    const std::string source = listed.value("fPath", "");
    std::string file;
    if (constexpr std::string_view kBytes = ";base64,";
        source.starts_with("data:")) {
      const size_t at = source.find(kBytes);
      const auto bytes = at == std::string::npos
                             ? std::nullopt
                             : phBase64Decode(std::string_view(source).substr(
                                   at + kBytes.size()));
      if (!bytes || bytes->size() < 4)
        return {};
      const std::string folder = std::format("cache://fonts/{:016x}",
                                             std::hash<std::string>()(*bytes));
      file = folder + "/" + phAssetFileName(name) +
             (bytes->starts_with("OTTO") ? ".otf" : ".ttf");
      if (PhFile::size(file) != bytes->size() || !PhFile::isFile(file)) {
        PhFile::makePath(folder);
        PhFile out(file);
        if (!out.open(PhFile::WriteOnly | PhFile::Truncate) ||
            !out.write(*bytes))
          return {};
      }
    } else if (!source.empty() && !_how.folder.empty() &&
               source.find(':') == std::string::npos && source.front() != '/' &&
               source.front() != '\\' && phStaysInside(source)) {
      file = _how.folder + "/" + source;
    }
    if (file.empty() || !PhFile::isFile(file))
      return {};
    auto resource = std::make_shared<PhFileFontResource>();
    resource->setSourcePath(file);
    return opened(std::move(resource), name);
  }

  // Of the name the file has for it, or another that has the letters.
  Font fontFor(const std::string &name, const std::u32string &letters) {
    const auto [at, isNew] = _fonts.try_emplace(name);
    if (isNew) {
      const PhArchive none;
      const PhArchive *listed = &none;
      for (const PhArchive &each : _file["fonts"]["list"].elements())
        if (each.value("fName", "") == name)
          listed = &each;
      const std::string family = listed->value("fFamily", "");
      std::string style = listed->value("fStyle", "");
      if (std::ranges::none_of(style, PhString::isAsciiAlnum))
        style.clear(); // "?", where it was not known
      at->second = broughtAlong(*listed, name);
      if (!at->second.face)
        if (const auto found = PhFontSystem::find(name, family, style)) {
          at->second = installed(*found);
          if (at->second.face && !isSame(found->postScriptName, name) &&
              !isSame(found->family, family.empty() ? name : family))
            note(std::format("The font {} is not on this computer: {} is in "
                             "its place.",
                             family.empty() ? name : family, at->second.name));
        }
    }
    const Font &own = at->second;
    std::set<char32_t> missing;
    size_t least = own.face ? missingIn(*own.face, letters, &missing) : 1;
    if (!own.face || least == 0)
      return own;
    Font best = own;
    constexpr size_t kMostTried = 8;
    for (std::set<char32_t> tried; least > 0 && tried.size() < kMostTried;) {
      const auto next = std::ranges::find_if(
          missing, [&](char32_t each) { return !tried.contains(each); });
      if (next == missing.end())
        break;
      tried.insert(*next);
      const auto [spare, isNew] = _spares.try_emplace({*next, own.weight});
      if (isNew)
        if (const auto found = PhFontSystem::findFor(*next, own.weight))
          spare->second = installed(*found);
      const Font &other = spare->second;
      if (!other.face)
        continue;
      std::set<char32_t> still;
      if (const size_t count = missingIn(*other.face, letters, &still);
          count < least) {
        least = count;
        best = other;
        missing = std::move(still);
      }
    }
    if (best.resource != own.resource)
      note(std::format("{} has not all the letters: {} is in its place.",
                       own.name, best.name));
    else
      note(std::format("{} has not all the letters.", own.name));
    return best;
  }
  static bool isSame(const std::string &a, const std::string &b) {
    const auto plain = [](const std::string &name) {
      std::string made;
      for (const char c : name)
        if (c != ' ' && c != '-' && c != '_')
          made += PhString::toAsciiLower(c);
      return made;
    };
    return plain(a) == plain(b);
  }

  // One layer for each thing it says, there as long as it does.
  void texts(const PhArchive &from, const Place &within, const Clock &clock) {
    const PhArchive &text = from["t"];
    const PhArchive document = openOr(text["d"]);
    struct Said {
      double at = -std::numeric_limits<double>::infinity();
      const PhArchive *what = nullptr;
      std::string text;
    };
    std::vector<Said> all;
    const auto say = [&](double at, const PhArchive &what) {
      if (!what.isObject())
        return;
      std::string words = what.value("t", "");
      if (const auto given = _how.values.find(text["d"].value("sid", ""));
          given != _how.values.end() && given->second.isString())
        words = PhArchive::fromVariant(given->second).asString();
      if (all.empty())
        at = -std::numeric_limits<double>::infinity();
      else if (*all.back().what == what)
        return;
      all.push_back({at, &what, std::move(words)});
    };
    const PhArchive &keys = document["k"];
    if (keys.isArray())
      for (const PhArchive &key : keys.elements())
        say(key["t"].asDouble(), key["s"]);
    else
      say(0.0, keys.has("s") && keys["s"].isObject() ? keys["s"] : keys);
    if (document["x"].isString())
      note("What an expression does is left out.");

    const std::string name = nameOf(from, "Text");
    PhLayer *along = nullptr;
    if (text["p"]["m"].isNumber()) {
      along = textPath(from, within, clock);
      if (!along)
        note("A text along a path is straight: the file does not have it.");
    }
    for (size_t i = 0; i < all.size() && spend(); ++i)
      textLayer(*all[i].what, all[i].text, text,
                all.size() > 1 ? std::format("{} {}", name, i + 1) : name,
                along, within, clock, all[i].at,
                i + 1 < all.size() ? all[i + 1].at
                                   : std::numeric_limits<double>::infinity());
  }

  void textLayer(const PhArchive &said, const std::string &words,
                 const PhArchive &whole, const std::string &name,
                 PhLayer *along, const Place &within, const Clock &clock,
                 double from, double to) {
    const double size = said["s"].asDouble();
    const int64_t capitals = said["ca"].asInt();
    std::u32string letters = lettersOf(words, capitals == 1 || capitals == 2);
    if (!(size > 0.0) || !(size < 1e5) ||
        std::ranges::all_of(letters, phIsSpace))
      return;
    const Font font = fontFor(said.value("f", ""), letters);
    if (!font.face) {
      note("Texts are left out: there is no font for them.");
      return;
    }
    if (capitals == 2)
      note("Small capitals are as large as the others.");
    PhLayer *made = layer(*within.in, name);
    during(*made, clock, from, to);
    if (const auto times = _times.find(made);
        times != _times.end() && times->second.empty()) {
      forget(*made);
      within.in->takeChild(made);
      return;
    }

    const double tracking = said["tr"].asDouble() * 1e-3;
    const auto two = [&](const char *key) {
      return std::pair{said[key][size_t{0}].asDouble(),
                       said[key][size_t{1}].asDouble()};
    };
    const auto [boxWidth, boxHeight] = two("sz");
    const auto [boxX, boxY] = two("ps");
    if (boxWidth > 0.0) {
      const size_t before = std::ranges::count(letters, U'\n');
      letters = wrapped(letters, *font.face, widthsOf(said.value("f", "")),
                        boxWidth / size, tracking);
      if (std::ranges::count(letters, U'\n') > std::ptrdiff_t(before))
        note("The lines of a text in a box end where they do now, whatever is "
             "written there then.");
    }
    const int64_t side = said["j"].asInt();
    const float part = side == 1 ? 1.0f : side == 2 ? 0.5f : 0.0f;
    const PhFontMetrics &metrics = font.face->metrics();
    // Its size is a whole number, and the layer makes up for the rest.
    const int pixels = std::max(static_cast<int>(std::lround(size)), 1);
    const double larger = size / pixels;

    add<PhRendererLayerComponent>(*made);
    auto *text = add<PhTextLayerComponent>(*made);
    text->setAlign(side == 1   ? PhTextAlign::Right
                   : side == 2 ? PhTextAlign::Center
                               : PhTextAlign::Left);
    if (const double height = said["lh"].asDouble();
        height > 0.0 && metrics.lineHeight > 0.0f)
      text->setLineSpacing(
          static_cast<float>(height / (metrics.lineHeight * size)));
    text->setLetterSpacing(static_cast<float>(tracking));
    text->setText(phFromCodePoints(letters));
    text->setFontSize(pixels);
    text->setFont(PhRef<PhFontResource>(font.resource));
    const bool hasLine = hasOutline(said);
    // Without a colour the letters are but their outlines.
    const PhColor fill = textColor(said["fc"], hasLine);
    text->setColor(fill);
    if (hasLine) {
      text->setOutlineWidth(static_cast<float>(said["sw"].asDouble() / larger));
      text->setOutlineColor(textColor(said["sc"]));
      text->setOutlineBehind(said.has("of") && !said["of"].asBool());
    }

    // By its first line, which stays where it is however many there are.
    made->setPivot({part, 1.0f});
    made->setScale({static_cast<float>(larger), static_cast<float>(larger)});
    double base = boxY - said["ls"].asDouble();
    if (boxHeight > 0.0)
      base += std::min(ascentOf(said.value("f", ""), metrics.ascent) * size,
                       boxHeight);
    made->setPosition(
        within.from +
        PhVector2f(static_cast<float>(boxX + boxWidth * part),
                   static_cast<float>(metrics.ascent * size - base)));

    if (along)
      goAlong(*made, *along, whole["p"], larger, said["ls"].asDouble(), clock);

    const double capital = font.face->glyphMetrics(U'H').bearingY;
    for (const PhArchive &animator : whole["a"].elements())
      moveLetters(*made, animator, whole["m"], letters, larger,
                  (capital > 0.0 ? capital : metrics.ascent) * size, *text,
                  clock);
  }

  // The mask a text runs along, as a shape that is not seen; none if there is
  // no such mask.
  PhLayer *textPath(const PhArchive &from, const Place &within,
                    const Clock &clock) {
    const int64_t which = from["t"]["p"]["m"].asInt(-1);
    const auto &masks = from["masksProperties"].elements();
    if (which < 0 || static_cast<size_t>(which) >= std::size(masks))
      return nullptr;
    const PhArchive &mask = from["masksProperties"][static_cast<size_t>(which)];
    Contour contour;
    contour.path = keep(Value::pathOf(openOr(mask["pt"])));
    contour.clock = &clock;
    contour.name = nameOf(mask, "Path");
    return shape(contour, within, {}, {}, false, false).layer;
  }
  // `larger` is how much larger the letters are than on their layer.
  void goAlong(PhLayer &on, PhLayer &path, const PhArchive &how, double larger,
               double higher, const Clock &clock) {
    auto *made = add<PhTextPathLayerComponent>(on);
    made->setPath(PhRef<PhLayer>(&path));
    _held.insert(&path);
    _held.insert(&on);
    drive(*made, "startMargin",
          {of(value(how["f"], 1), &clock, 0, 1.0 / larger)}, kPixels);
    drive(*made, "endMargin", {of(value(how["l"], 1), &clock, 0, 1.0 / larger)},
          kPixels);
    made->setDistance(static_cast<float>(higher / larger));
    const auto is = [&](const char *key, double otherwise) {
      const Value *at = value(how[key], 1, otherwise);
      if (at->moves())
        note("How a text lies along its path does not change.");
      return at->at(0.0, 0) != 0.0;
    };
    made->setReversed(is("r", 0.0));
    made->setPerpendicular(is("p", 1.0));
    made->setJustified(is("a", 0.0));
  }

  // Of the letters of a font as the file has them: so its lines end where they
  // did, whatever is in the place of it here.
  const std::map<char32_t, double> &widthsOf(const std::string &name) {
    const auto [at, isNew] = _widths.try_emplace(name);
    auto &widths = at->second;
    if (!isNew)
      return widths;
    for (const PhArchive &font : _file["fonts"]["list"].elements())
      if (font.value("fName", "") == name)
        for (const PhArchive &each : _file["chars"].elements())
          if (each["fFamily"] == font["fFamily"] &&
              each["style"] == font["fStyle"] && each["w"].isNumber())
            if (const auto letter = phCodePoints(each.value("ch", ""));
                letter.size() == 1)
              widths.try_emplace(letter[0], each["w"].asDouble() * 0.01);
    return widths;
  }
  // Of the first line in a box, for a font size of 1.
  double ascentOf(const std::string &name, double otherwise) const {
    for (const PhArchive &each : _file["fonts"]["list"].elements())
      if (const double ascent = each["ascent"].asDouble();
          ascent > 0.0 && each.value("fName", "") == name)
        return ascent * 0.01;
    return otherwise;
  }
  static bool hasOutline(const PhArchive &said) {
    const double width = said["sw"].asDouble();
    return said["sc"].size() >= 3 && width > 0.0 && width < 1e5;
  }
  PhColor textColor(const PhArchive &color, bool isNoneWithout = false) const {
    if (isNoneWithout && color.size() < 3)
      return PhColor(0.0f, 0.0f, 0.0f, 0.0f);
    const auto part = [&](size_t i) {
      return static_cast<float>(std::clamp(color[i].asDouble(), 0.0, 1.0));
    };
    return tinted({part(0), part(1), part(2), 1.0f});
  }

  // One of the things that move, fade or colour a part of its letters. `larger`
  // is how much larger they are than on their layer, and `capital` how high.
  void moveLetters(PhLayer &on, const PhArchive &from,
                   const PhArchive &grouping, const std::u32string &letters,
                   double larger, double capital,
                   const PhTextLayerComponent &text, const Clock &clock) {
    using Animator = PhTextAnimatorLayerComponent;
    using Falloff = Animator::Falloff;
    using Unit = Animator::Unit;
    const PhArchive &range = from["s"], &style = from["a"];
    if (range["t"].asInt() == 1) {
      note("What an expression does is left out.");
      return;
    }
    const auto number = [&](const PhArchive &of, const char *key,
                            double otherwise = 0.0) {
      return value(of[key], 1, otherwise);
    };
    const auto isSet = [&](const PhArchive &of, const char *key,
                           double otherwise = 0.0) {
      if (!of.has(key))
        return false;
      const Value *at = value(of[key], 1, otherwise);
      return at->moves() || at->at(0.0, 0) != otherwise;
    };
    auto *made = add<Animator>(on);
    constexpr Unit kUnits[]{Unit::Characters, Unit::Letters, Unit::Words,
                            Unit::Lines};
    const auto kind =
        static_cast<size_t>(std::clamp<int64_t>(range["b"].asInt(1), 1, 4) - 1);
    made->setUnit(kUnits[kind]);
    made->setSelection(Animator::Selection::Range);
    if (range["rn"].asInt() != 0 || range["rn"].asBool()) {
      made->setOrder(Animator::Order::Random);
      note("Letters in a random order come in another one.");
    }
    constexpr Falloff kFalloffs[]{Falloff::Square,   Falloff::RampUp,
                                  Falloff::RampDown, Falloff::Triangle,
                                  Falloff::Round,    Falloff::Smooth};
    const auto shape = static_cast<size_t>(
        std::clamp<int64_t>(range["sh"].asInt(1), 1, 6) - 1);
    made->setFalloff(kFalloffs[shape]);
    if (shape == 0)
      drive(*made, "smoothness",
            {of(number(range, "sm", 100.0), &clock, 0, 0.01)});
    else if (isSet(range, "xe") || isSet(range, "ne"))
      note("What moves the letters of a text does so evenly.");

    // By the part of the text, or by how many of them.
    const bool isCounted = range["r"].asInt(1) == 2;
    const double count =
        isCounted ? std::max(countOf(letters, kind), 1) : 100.0;
    drive(*made, "start", {of(number(range, "s"), &clock, 0, 1.0 / count)});
    drive(*made, "end",
          {of(number(range, "e", count), &clock, 0, 1.0 / count)});
    drive(*made, "offset", {of(number(range, "o"), &clock, 0, 1.0 / count)});
    drive(*made, "amount", {of(number(range, "a", 100.0), &clock, 0, 0.01)});

    if (style.has("p")) {
      const Value *place = value(style["p"], 2);
      drive(*made, "position",
            {of(place, &clock, 0, 1.0 / larger),
             of(place, &clock, 1, -1.0 / larger)},
            kPixels);
    }
    if (style.has("r"))
      drive(*made, "rotation", {of(number(style, "r"), &clock, 0, -1.0)},
            kPixels);
    if (style.has("s")) {
      const Value *scale = value(style["s"], 2, 100.0);
      drive(*made, "scale",
            {of(scale, &clock, 0, 0.01), of(scale, &clock, 1, 0.01)});
    }
    if (style.has("r") || style.has("s")) {
      // Each about the middle of its foot, if the file says nothing else.
      const Value *align = value(grouping["a"], 2),
                  *anchor = value(style["a"], 2);
      made->setAnchor(
          {0.5f, static_cast<float>(-(align->at(0.0, 1) * 0.01 * capital +
                                      anchor->at(0.0, 1)) /
                                    capital)});
      const int64_t group = grouping["g"].asInt(1);
      if ((kind == 2 && group != 2) || (kind == 3 && group != 3) ||
          (kind < 2 && group != 1) || align->at(0.0, 0) != 0.0 ||
          anchor->at(0.0, 0) != 0.0 || anchor->moves() || align->moves())
        note("The letters of a text turn and grow about other places.");
    }
    if (style.has("t"))
      drive(*made, "letterSpacing",
            {of(number(style, "t"), &clock, 0, 1.0 / larger)}, kPixels);
    if (style.has("o"))
      drive(*made, "opacity", {of(number(style, "o", 100.0), &clock, 0, 0.01)});
    // The colours of the letters and of their outlines, with the opacity each
    // has by itself.
    const auto recolor = [&](const char *key, const char *opacity,
                             const char *property, const PhColor &own) {
      const bool isColored = style.has(key);
      const Value *color = value(style[key], 3);
      const auto part = [&](size_t i, float otherwise) {
        return isColored ? of(color, &clock, i, tintOf(i)) : still(otherwise);
      };
      drive(*made, property,
            {part(0, own.r), part(1, own.g), part(2, own.b),
             of(number(style, opacity, 100.0), &clock, 0,
                isColored ? 0.01 : own.a * 0.01)});
    };
    if (style.has("fc") || style.has("fo")) {
      made->setRecolors(true);
      recolor("fc", "fo", "color", text.color());
    }
    const bool hasLine = text.outlineWidth() > 0.0f;
    if (hasLine && (style.has("sc") || style.has("so"))) {
      made->setRecolorsOutline(true);
      recolor("sc", "so", "outlineColor", text.outlineColor());
    }
    for (const char *key :
         {"fh", "fs", "fb", "sw", "ls", "sk", "rx", "ry", "bl"})
      if (isSet(style, key))
        note("Letters are moved, turned, scaled, faded and coloured. What else "
             "the file does to them is left out.");
  }
  // Characters, those that are no spaces, words or lines.
  static int countOf(const std::u32string &letters, size_t kind) {
    int count = 0;
    bool begins = true;
    for (const char32_t letter : letters) {
      if (letter == U'\n') {
        begins = true;
        continue;
      }
      const bool isSpace = phIsSpace(letter);
      if (kind == 0 || (kind == 1 && !isSpace) ||
          (kind >= 2 && begins && (kind == 3 || !isSpace)))
        ++count;
      begins = kind == 2 && isSpace;
    }
    return count;
  }

  // When a layer is there, in frames.
  void during(PhLayer &layer, const Clock &clock, double from, double to) {
    std::vector<std::pair<double, double>> all;
    if (clock.isSteady()) {
      const double start = std::max(clock.secondsAt(from), 0.0),
                   end = std::min(clock.secondsAt(to), _length);
      if (start <= 1e-6 && end >= _length - 1e-6)
        return;
      if (end > start)
        all.emplace_back(start, end);
    } else {
      const double count =
          std::clamp(std::ceil(_length * _rate), 1.0, kMostFrames);
      for (double i = 0.0; i < count; ++i) {
        const double now = i / _rate, frame = clock.frameAt(now);
        if (!(frame >= from - 1e-6 && frame < to - 1e-6))
          continue;
        if (!all.empty() && now - all.back().second < 1e-6)
          all.back().second = (i + 1.0) / _rate;
        else
          all.emplace_back(now, (i + 1.0) / _rate);
      }
      if (all.size() == 1 && all.front().first <= 1e-6 &&
          all.front().second >= _length - 1e-6)
        return;
    }
    _times[&layer] = std::move(all);
  }

  // ── Masks and effects ──────────────────────────────────────────────────

  struct MaskStep {
    Matte mode = Matte::Alpha;
    std::vector<const PhArchive *> masks; // together
  };
  std::vector<MaskStep> maskSteps(const std::vector<const PhArchive *> &masks) {
    std::vector<MaskStep> steps;
    std::string before;
    for (const PhArchive *mask : masks) {
      const std::string mode = mask->value("mode", "a");
      const bool inverted = (*mask)["inv"].asBool();
      const bool adds = mode == "a" || mode == "l";
      if (mode != "a" && mode != "s" && mode != "i")
        note("A mask that is mixed with the others is added to them.");
      const Matte how =
          (mode == "s") != inverted ? Matte::InvertedAlpha : Matte::Alpha;
      const bool isMore = !steps.empty() && steps.back().mode == how &&
                          before == mode && !inverted && mode != "i";
      if (adds && !steps.empty() && !isMore)
        note("A mask added after others cuts what they left.");
      if (isMore)
        steps.back().masks.push_back(mask);
      else
        steps.push_back({how, {mask}});
      before = inverted ? std::string() : mode;
    }
    return steps;
  }
  void maskShape(const PhArchive &mask, const Place &place,
                 const Clock &clock) {
    Contour contour;
    contour.path = keep(Value::pathOf(openOr(mask["pt"])));
    contour.clock = &clock;
    contour.name = nameOf(mask, "Mask");
    State state;
    Paint &white = state.paints.emplace_back();
    white.color = keep(Value(Numbers{1.0, 1.0, 1.0}));
    white.opacity = value(mask["o"], 1, 100.0);
    const Value *wider = value(mask["x"], 1);
    if (wider->moves() || wider->at(0.0, 0) != 0.0) {
      Modifier &offset = state.modifiers.emplace_back();
      offset.kind = Modifier::Kind::Offset;
      offset.amount = wider;
    }
    outlines({contour}, state, place, contour.name);
  }

  void effects(const PhArchive &list, PhLayer &shown, const Clock &clock) {
    for (const PhArchive &effect : list.elements()) {
      if (effect.has("en") && effect["en"].asInt() == 0 &&
          !effect["en"].asBool())
        continue;
      const PhArchive &values = effect["ef"];
      switch (effect["ty"].asInt()) {
      case 0:
      case 5: // what expressions read
        break;
      case 29: {
        auto *blur = add<PhBlurLayerComponent>(shown);
        _held.insert(&shown);
        drive(*blur, "radius",
              {of(value(values[size_t{0}]["v"], 1), &clock, 0, 0.6)}, kPixels);
        const Value *way = value(values[size_t{1}]["v"], 1, 1.0);
        if (way->at(0.0, 0) > 1.0)
          note("A blur that is wider one way is as wide in all.");
        break;
      }
      default:
        note("Effects other than a blur are left out.");
        break;
      }
    }
  }

  // ── Shapes ─────────────────────────────────────────────────────────────

  PhColor tinted(const PhColor &color) const {
    if (_isMatte)
      return color;
    const PhColor &tint = _how.tint;
    return {color.r * tint.r, color.g * tint.g, color.b * tint.b, color.a};
  }
  double tintOf(size_t part) const {
    const PhColor &tint = _how.tint;
    return _isMatte ? 1.0 : part == 0 ? tint.r : part == 1 ? tint.g : tint.b;
  }

  static PhShapeLayerComponent *shapeOn(PhLayer &layer, Kind kind) {
    add<PhRendererLayerComponent>(layer);
    auto *shape = add<PhShapeLayerComponent>(layer);
    shape->setKind(kind);
    shape->setFill(Fill::None);
    shape->setLineWidth(0.0f);
    return shape;
  }

  static bool isPaint(const std::string &type) {
    return type == "fl" || type == "st" || type == "gf" || type == "gs";
  }
  static bool isOutline(const std::string &type) {
    return type == "sh" || type == "rc" || type == "el" || type == "sr";
  }

  // Whether a group is only outlines that stay where they are: they are one
  // with those around it.
  bool isOnlyOutlines(const PhArchive &items, int depth) {
    if (depth > kMostNested)
      return false;
    for (const PhArchive &item : items.elements()) {
      const std::string type = item.value("ty", "");
      if (item["hd"].asBool() || isOutline(type))
        continue;
      if (type == "gr") {
        if (!isOnlyOutlines(item["it"], depth + 1))
          return false;
      } else if (type != "tr") {
        return false;
      } else if (const Transform by = transform(item, _clocks.front());
                 by.moves() || by.opacity->moves() ||
                 by.opacity->at(0.0, 0) != 100.0) {
        return false;
      }
    }
    return true;
  }
  void gather(const PhArchive &items, const PhVectorTransform &places,
              const Clock &clock, std::vector<Contour> &into, size_t at) {
    PhVectorTransform within = places;
    for (const PhArchive &item : items.elements())
      if (item.value("ty", "") == "tr" && !item["hd"].asBool())
        within = joined(placesOf(transform(item, clock), 0.0), places);
    for (const PhArchive &item : items.elements()) {
      if (item["hd"].asBool() || !spend())
        continue;
      const std::string type = item.value("ty", "");
      const size_t before = into.size();
      if (type == "gr")
        gather(item["it"], within, clock, into, at);
      else if (isOutline(type))
        into.insert(into.begin() + static_cast<std::ptrdiff_t>(at),
                    contour(item, type, within, clock));
      at += into.size() - before;
    }
  }

  Contour contour(const PhArchive &item, const std::string &type,
                  const PhVectorTransform &places, const Clock &clock) {
    Contour made;
    made.clock = &clock;
    made.places = places;
    made.isReversed = item["d"].asInt() == 3;
    if (type == "sh") {
      made.name = nameOf(item, "Path");
      made.path = keep(Value::pathOf(openOr(item["ks"])));
      if (item["ks"]["x"].isString())
        note("What an expression does is left out.");
      return made;
    }
    made.place = value(item["p"], 2);
    if (type == "sr") {
      made.kind = item["sy"].asInt(1) == 2 ? Contour::Kind::Polygon
                                           : Contour::Kind::Star;
      made.name = nameOf(item, "Star");
      made.points = value(item["pt"], 1);
      made.turn = value(item["r"], 1);
      made.outer = value(item["or"], 1);
      made.outerRound = value(item["os"], 1);
      made.inner = value(item["ir"], 1);
      made.innerRound = value(item["is"], 1);
      return made;
    }
    made.kind =
        type == "rc" ? Contour::Kind::Rectangle : Contour::Kind::Ellipse;
    made.name = nameOf(item, type == "rc" ? "Rectangle" : "Ellipse");
    made.size = value(item["s"], 2);
    made.round = value(item["r"], 1);
    return made;
  }

  Paint paint(const PhArchive &item, const std::string &type) {
    Paint made;
    made.isLine = type == "st" || type == "gs";
    made.opacity = value(item["o"], 1, 100.0);
    made.rule = item["r"].isNumber() && item["r"].asInt() == 2
                    ? PhOutlines::Rule::EvenOdd
                    : PhOutlines::Rule::NonZero;
    if (type == "gf" || type == "gs") {
      made.fill = item["t"].asInt(1) == 2 ? Fill::Radial : Fill::Linear;
      made.start = value(item["s"], 2);
      made.end = value(item["e"], 2);
      const PhArchive gradient = gradientOr(item["g"]);
      made.stopCount =
          static_cast<size_t>(std::max<int64_t>(gradient["p"].asInt(), 0));
      made.stops = value(gradient["k"], 0);
      if (made.stops->count() < 4)
        made.stops = keep(Value(Numbers{0.0, 1.0, 1.0, 1.0}));
      made.away = value(item["h"], 1);
      made.beside = value(item["a"], 1);
    } else {
      made.color = value(item["c"], 3);
    }
    if (!made.isLine)
      return made;
    made.width = value(item["w"], 1);
    // Round where the file does not say, as players have it.
    made.cap = item["lc"].asInt(2);
    made.join = item["lj"].asInt(2);
    made.miter = item["ml"].asDouble(4.0);
    for (const PhArchive &dash : item["d"].elements())
      if (dash.value("n", "") == "o")
        made.dashOffset = value(dash["v"], 1);
      else
        made.dashes.push_back(value(dash["v"], 1));
    return made;
  }

  std::optional<Modifier>
  modifier(const PhArchive &item, const std::string &type, const Clock &clock) {
    Modifier made;
    if (type == "tm") {
      made.start = value(item["s"], 1);
      made.end = value(item["e"], 1, 100.0);
      made.offset = value(item["o"], 1);
      made.inTurn = item["m"].asInt(1) == 2;
    } else if (type == "rd") {
      made.kind = Modifier::Kind::Round;
      made.amount = value(item["r"], 1);
    } else if (type == "op") {
      made.kind = Modifier::Kind::Offset;
      made.amount = value(item["a"], 1);
      made.join = item["lj"].asInt(1);
      made.miter = value(item["ml"], 1, 4.0)->at(0.0, 0);
    } else if (type == "rp") {
      made.kind = Modifier::Kind::Repeat;
      made.copies = value(item["c"], 1);
      made.offset = value(item["o"], 1);
      made.under = item["m"].asInt(1) != 2;
      made.step = transform(item["tr"], clock);
      made.startOpacity = value(item["tr"]["so"], 1, 100.0);
      made.endOpacity = value(item["tr"]["eo"], 1, 100.0);
    } else {
      note(type == "mm"   ? "Merge Paths is left out."
           : type == "pb" ? "Pucker & Bloat is left out."
           : type == "zz" ? "Zig Zag is left out."
                          : "Twist is left out.");
      return std::nullopt;
    }
    return made;
  }

  // From the last one, which is the lowest, up.
  void shapes(const PhArchive &items, State state, const Place &place,
              const Clock &clock, int depth) {
    if (!items.isArray() || depth > kMostNested)
      return;
    // What is drawn: outlines, or a group. As many of the paints and modifiers
    // are for it as there are below it.
    struct Step {
      std::vector<Contour> run;
      const PhArchive *group = nullptr;
      size_t paints = 0, modifiers = 0;
    };
    std::vector<Step> steps;
    bool isOpen = false; // outlines come to those of the last step
    const auto run = [&]() -> std::vector<Contour> & {
      if (!isOpen)
        steps.push_back(
            {{}, nullptr, state.paints.size(), state.modifiers.size()});
      isOpen = true;
      return steps.back().run;
    };
    for (size_t i = items.size(); i-- > 0;) {
      const PhArchive &item = items[i];
      const std::string type = item.value("ty", "");
      if (item["hd"].asBool() || !spend())
        continue;
      if (isOutline(type)) {
        auto &to = run();
        to.insert(to.begin(), contour(item, type, kIdentity, clock));
        continue;
      }
      if (type == "gr" && isOnlyOutlines(item["it"], 0)) {
        gather(item["it"], kIdentity, clock, run(), 0);
        continue;
      }
      if (type == "tr" || type.empty())
        continue;
      isOpen = false;
      if (type == "gr") {
        steps.push_back(
            {{}, &item, state.paints.size(), state.modifiers.size()});
      } else if (isPaint(type)) {
        state.paints.push_back(paint(item, type));
        state.paints.back().back = state.baked;
      } else if (auto made = modifier(item, type, clock)) {
        made->back = state.baked;
        state.modifiers.push_back(std::move(*made));
      }
    }

    // With the paints from `first` on, up to the one before `end`.
    const auto stateOf = [&](const Step &step, size_t first, size_t end) {
      const auto paints = state.paints.begin();
      const auto modifiers = state.modifiers.begin();
      return State{
          {paints + static_cast<std::ptrdiff_t>(first),
           paints + static_cast<std::ptrdiff_t>(end)},
          {modifiers, modifiers + static_cast<std::ptrdiff_t>(step.modifiers)},
          state.baked};
    };
    const auto draw = [&](const Step &step, size_t first, size_t end) {
      std::vector<Contour> outline = step.run;
      for (Contour &each : outline)
        each.baked = state.baked;
      if (!outline.empty() && first < end)
        outlines(outline, stateOf(step, first, end), place,
                 outline.front().name);
    };
    // A paint lies where it is in the list. What is over a group is painted
    // under it with those that are.
    size_t done = 0;
    for (size_t i = 0; i < steps.size() && !_made.isTooMuch; ++i) {
      const Step &step = steps[i];
      if (!step.group) {
        draw(step, done, step.paints);
        continue;
      }
      for (size_t over = i + 1; over < steps.size(); ++over)
        draw(steps[over], done, step.paints);
      done = step.paints;
      subgroup(*step.group, stateOf(step, 0, step.paints), place, clock, depth);
    }
  }

  void subgroup(const PhArchive &item, State state, const Place &place,
                const Clock &clock, int depth) {
    const PhArchive &inner = item["it"];
    const PhArchive *by = nullptr;
    for (const PhArchive &each : inner.elements())
      if (each.value("ty", "") == "tr" && !each["hd"].asBool())
        by = &each;
    const Transform how = transform(by ? *by : PhArchive(), clock);
    Places places{placesOf(how, clock.frameAt(0.0)), nullptr};
    if (how.moves())
      places.other = [how](double frame) { return placesOf(how, frame); };
    const bool isBaked = !state.baked.isNone() || !isKept(state, places, clock);
    Moved own;
    if (isBaked) {
      own.layer = layer(*place.in, nameOf(item, "Group"));
      own.layer->setPosition({0.0f, 0.0f});
      own.within = {own.layer, place.from};
      state.baked = chained(places, state.baked);
    } else {
      own = moved(how, place, nameOf(item, "Group"));
      const Places back = opposite(places);
      for (Paint &paint : state.paints)
        paint.back = chained(paint.back, back);
      for (Modifier &modifier : state.modifiers)
        modifier.back = chained(modifier.back, back);
    }
    drive(*own.layer, "opacity", {of(how.opacity, &clock, 0, 0.01)});
    if (item["bm"].asInt() > 0 && item["bm"].asInt() <= 17) {
      group(*own.layer)
          ->setBlendMode(static_cast<PhGroupLayerComponent::BlendMode>(
              item["bm"].asInt()));
      _held.insert(own.layer);
    }
    shapes(inner, std::move(state), own.within, clock, depth + 1);
  }
  // Whether what is around a group can be on a layer that moves as the group
  // does: lines are as wide there, and gradients and copies as they were, only
  // where it is turned and as large all the time.
  bool isKept(const State &state, const Places &places,
              const Clock &clock) const {
    const bool isAny =
        std::ranges::any_of(state.paints,
                            [](const Paint &each) {
                              return each.isLine || each.fill != Fill::Solid;
                            }) ||
        std::ranges::any_of(state.modifiers, [](const Modifier &each) {
          return each.kind != Modifier::Kind::Trim;
        });
    if (!isAny)
      return true;
    const int looks =
        places.moves() ? static_cast<int>(
                             std::clamp(std::ceil(_length * _rate), 1.0, 600.0))
                       : 0;
    float first = 0.0f;
    for (int i = 0; i <= looks; ++i) {
      const PhVectorTransform m =
          places.at(clock.frameAt(looks ? _length * i / looks : 0.0));
      const float x = std::hypot(m[0], m[1]), y = std::hypot(m[2], m[3]);
      if (i == 0)
        first = x;
      if (!(first > 1e-6f) || std::abs(x - y) > first * 1e-3f ||
          std::abs(x - first) > first * 1e-3f ||
          std::abs(m[0] * m[2] + m[1] * m[3]) > first * first * 1e-3f)
        return false;
    }
    return true;
  }

  // A fill and the line over it are one shape; each other one is a shape of its
  // own over it.
  void outlines(const std::vector<Contour> &all, const State &state,
                const Place &place, const std::string &name) {
    std::vector<Contour> contours;
    for (const Contour &each : all)
      if (each.moves() || pointsAt(each, 0.0).size() >= Value::kPoint)
        contours.push_back(each);
    if (contours.empty())
      return;
    for (size_t i = 0; i < state.paints.size() && !_made.isTooMuch; ++i) {
      const Paint &lower = state.paints[i];
      const Paint *over =
          i + 1 < state.paints.size() ? &state.paints[i + 1] : nullptr;
      if (lower.isLine) {
        lines(contours, lower, state, place);
        continue;
      }
      if (!(over && over->isLine)) {
        filled(contours, lower, nullptr, state, place, name);
        continue;
      }
      ++i;
      if (!filled(contours, lower, over, state, place, name))
        lines(contours, *over, state, place);
    }
  }

  void lines(const std::vector<Contour> &contours, const Paint &paint,
             const State &state, const Place &place) {
    for (size_t i = 0; i < contours.size(); ++i) {
      const Made one = shape(contours[i], place, state, {&paint}, false, false);
      modify(*one.layer, state, one, contours, i, false);
      paintLine(one, paint);
    }
  }

  // Whether the line is there too, where there is one.
  bool filled(const std::vector<Contour> &contours, const Paint &paint,
              const Paint *line, const State &state, const Place &place,
              const std::string &name) {
    const bool isOne = line && std::ranges::all_of(contours, [](const auto &c) {
                         return c.isClosed();
                       });
    const std::vector<const Paint *> paints{&paint, isOne ? line : &paint};
    if (contours.size() == 1) {
      const Made one = shape(contours[0], place, state, paints, true, false);
      modify(*one.layer, state, one, contours, 0, false);
      paintFill(one, paint);
      if (isOne)
        paintLine(one, *line);
      return isOne;
    }
    const auto islands = islandsOf(contours, paint.rule);
    if (!islands) {
      crossing(contours, paint, state, place, name);
      return false;
    }
    for (const auto &island : *islands) {
      const Contour &main = contours[island.outline];
      const bool hasHoles = !island.holes.empty();
      const Made one = shape(main, place, state, paints, true, hasHoles);
      modify(*one.layer, state, one, contours, island.outline, false);
      const PhVector2f middle = one.box.middle();
      for (const size_t each : island.holes)
        taken(*one.layer, contours, each, state,
              {one.layer, {-middle.x(), middle.y()}}, "Hole");
      if (hasHoles)
        merge(*one.layer, PhShapeMergeLayerComponent::Operation::Subtract);
      paintFill(one, paint);
      if (isOne)
        paintLine(one, *line);
    }
    return isOne;
  }
  void taken(PhLayer &, const std::vector<Contour> &contours, size_t index,
             const State &state, const Place &place, const char *name) {
    const Made part =
        shape(contours[index], place, state, {}, true, false, name);
    part.shape->setFill(Fill::Solid);
    modify(*part.layer, state, part, contours, index, true);
  }
  // Before what is there several times, which is all of it then.
  static void merge(PhLayer &layer,
                    PhShapeMergeLayerComponent::Operation operation) {
    auto made = std::make_shared<PhShapeMergeLayerComponent>();
    made->setOperation(operation);
    const auto *repeater = layer.getComponent<PhShapeRepeaterLayerComponent>();
    size_t at = layer.componentCount();
    for (size_t i = 0; i < layer.componentCount(); ++i)
      if (repeater && layer.nodeComponentShared(i).get() == repeater)
        at = i;
    layer.insertNodeComponent(std::move(made), at);
  }

  // Which is a hole in which, the same all the time.
  std::optional<std::vector<PhShapeLayers::Island>>
  islandsOf(const std::vector<Contour> &contours, PhOutlines::Rule rule) const {
    const auto now = [&](double seconds) {
      std::vector<PhVectorPath> paths;
      for (const Contour &each : contours)
        paths.push_back(
            pathOf(pointsAt(each, each.clock->frameAt(seconds), false), true));
      return PhShapeLayers::islandsOf(paths, rule);
    };
    const auto first = now(0.0);
    if (!first ||
        std::ranges::none_of(contours, [](auto &c) { return c.changes(); }))
      return first;
    for (const double part : {0.25, 0.5, 0.75, 1.0}) {
      const auto other = now(_length * part);
      if (!other || other->size() != first->size())
        return std::nullopt;
      for (size_t i = 0; i < first->size(); ++i)
        if ((*other)[i].outline != (*first)[i].outline ||
            (*other)[i].holes != (*first)[i].holes)
          return std::nullopt;
    }
    return first;
  }

  // Outlines that cross one another.
  void crossing(const std::vector<Contour> &contours, const Paint &paint,
                const State &state, const Place &place,
                const std::string &name) {
    if (std::ranges::any_of(contours, [](auto &c) { return c.moves(); })) {
      if (paint.rule == PhOutlines::Rule::EvenOdd) {
        const Made one =
            shape(contours[0], place, state, {&paint}, true, true, name);
        modify(*one.layer, state, one, contours, 0, false);
        const PhVector2f middle = one.box.middle();
        for (size_t i = 1; i < contours.size(); ++i)
          taken(*one.layer, contours, i, state,
                {one.layer, {-middle.x(), middle.y()}}, "Part");
        merge(*one.layer, PhShapeMergeLayerComponent::Operation::Exclude);
        paintFill(one, paint);
        return;
      }
      note("Moving outlines that cross one another are filled one by one.");
      for (size_t i = 0; i < contours.size(); ++i) {
        const Made one =
            shape(contours[i], place, state, {&paint}, true, false);
        modify(*one.layer, state, one, contours, i, false);
        paintFill(one, paint);
      }
      return;
    }
    PhVectorDocument document;
    document.size = {2.0f, 2.0f};
    PhVectorDocument::Node &node = document.root;
    node.transform = {1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f};
    node.name = name;
    node.rule = paint.rule;
    node.fill.emplace().color = PhColor::White;
    for (const Contour &each : contours) {
      const PhVectorPath path = pathOf(pointsAt(each, 0.0), true);
      node.path.steps.insert(node.path.steps.end(), path.steps.begin(),
                             path.steps.end());
      node.path.points.insert(node.path.points.end(), path.points.begin(),
                              path.points.end());
    }
    PhShapeLayers::How how;
    how.size = document.size;
    PhShapeLayers::Made made = PhShapeLayers::make(document, how);
    _made.isTooMuch |= made.isTooMuch;
    for (const std::string &each : made.notes)
      note(each);
    // Its layers, out of the one around them.
    std::vector<std::unique_ptr<PhLayer>> parts = std::move(made.layers);
    if (parts.size() == 1 &&
        !parts.front()->getComponent<PhShapeLayerComponent>()) {
      const auto around = std::move(parts.front());
      parts.clear();
      while (around->childCount() > 0) {
        parts.push_back(around->takeChild(around->getChild(0)));
        parts.back()->setPosition(parts.back()->position() +
                                  around->position());
      }
    }
    for (auto &part : parts) {
      const PhVector2f at = part->position(), half(part->size() * 0.5f);
      const PhVector2f middle(at.x(), -at.y());
      part->setPosition(at + place.from);
      ++_layers;
      PhLayer *there = place.in->addChild(std::move(part));
      const Made one{there,
                     there->getComponent<PhShapeLayerComponent>(),
                     {middle - half, middle + half}};
      modify(*there, state, one, contours, 0, false);
      paintFill(one, paint);
    }
  }

  // ── One shape ──────────────────────────────────────────────────────────

  struct Made {
    PhLayer *layer = nullptr;
    PhShapeLayerComponent *shape = nullptr;
    Box box;
  };

  // `isFixed`: others are placed by its middle.
  Made shape(Contour contour, const Place &place, const State &state,
             const std::vector<const Paint *> &paints, bool isFilled,
             bool isFixed, const std::string &name = {}) {
    using Of = Contour::Kind;
    PhLayer *made = layer(*place.in, name.empty() ? contour.name : name);
    // What begins where the outline does, or lies where it is, needs that.
    bool needsPath = contour.places != kIdentity || !contour.baked.isNone(),
         isPlaced = isFixed;
    for (const Paint *paint : paints) {
      needsPath |= !paint->dashes.empty();
      isPlaced |= paint->fill != Fill::Solid;
    }
    for (const Modifier &each : state.modifiers) {
      needsPath |= each.kind == Modifier::Kind::Trim;
      isPlaced |= each.kind == Modifier::Kind::Repeat;
    }
    const Clock *clock = contour.clock;
    const bool isPlain =
        contour.kind == Of::Rectangle || contour.kind == Of::Ellipse;
    if (isPlain && !needsPath &&
        !(isPlaced && (contour.place->moves() || contour.size->moves()))) {
      auto *shape = shapeOn(
          *made, contour.kind == Of::Ellipse ? Kind::Ellipse : Kind::Rectangle);
      drive(*made, "position",
            {of(contour.place, clock, 0, 1.0, place.from.x()),
             of(contour.place, clock, 1, -1.0, place.from.y())},
            kPixels);
      drive(*made, "size",
            {of(contour.size, clock, 0), of(contour.size, clock, 1)}, kPixels);
      if (contour.kind == Of::Rectangle)
        drive(*shape, "cornerRadius", {of(contour.round, clock)}, kPixels);
      const PhVector2f middle(static_cast<float>(contour.place->at(0.0, 0)),
                              static_cast<float>(contour.place->at(0.0, 1)));
      const PhVector2f half(made->size() * 0.5f);
      return {made, shape, {middle - half, middle + half}};
    }
    auto *shape = shapeOn(*made, Kind::Path);
    // One that is turned and moved as it is, is a layer that is.
    PhVector2f from = place.from;
    bool isMoved = false;
    if ((contour.kind == Of::Star || contour.kind == Of::Polygon) &&
        !isPlaced && contour.places == kIdentity && contour.baked.isNone() &&
        (contour.place->moves() || contour.turn->moves())) {
      isMoved = true;
      drive(*made, "position",
            {of(contour.place, clock, 0, 1.0, from.x()),
             of(contour.place, clock, 1, -1.0, from.y())},
            kPixels);
      drive(*made, "rotation", {of(contour.turn, clock, 0, -1.0)}, kPixels);
      contour.place = keep(Value(Numbers{0.0, 0.0}));
      contour.turn = keep(Value(Numbers{0.0}));
    }
    const Box box = boxOf(contour);
    const PhVector2f size = box.size(), middle = box.middle();
    made->setSize(size);
    if (isMoved)
      made->setPivot(
          {0.5f - middle.x() / size.x(), 0.5f + middle.y() / size.y()});
    else
      made->setPosition(from + PhVector2f(middle.x(), -middle.y()));
    const bool closed = isFilled || contour.isClosed();
    const auto inLayer = [box, closed](const Numbers &points) {
      return outlineOf(points, box, closed);
    };
    if (!contour.moves())
      setWhole(*shape, "vectorShape",
               {wholeKey(0.0, inLayer(pointsAt(contour, 0.0)))});
    else if (contour.kind == Of::Path && clock->isSteady() &&
             !contour.baked.moves())
      setWhole(*shape, "vectorShape",
               wholeKeys(*contour.path, *clock, [&](Numbers points) {
                 move(points, contour.places);
                 move(points, contour.baked.still);
                 if (contour.isReversed)
                   reverse(points);
                 return inLayer(points);
               }));
    else
      setWhole(*shape, "vectorShape",
               sampledKeys(
                   [&](double seconds) {
                     return inLayer(pointsAt(contour, clock->frameAt(seconds)));
                   },
                   kPixels / std::max({size.x(), size.y(), 1.0f})));
    return {made, shape, box};
  }

  Box boxOf(const Contour &contour) const {
    std::optional<Box> all;
    const auto look = [&](double frame) {
      if (const auto bounds =
              pathOf(pointsAt(contour, frame), contour.isClosed())
                  .bounds(kIdentity))
        include(all, bounds->least, bounds->most);
    };
    look(contour.clock->frameAt(0.0));
    if (contour.moves()) {
      const int looks = static_cast<int>(
          std::clamp(std::ceil(_length * _rate), 1.0, double(kMostLooks)));
      for (int i = 1; i <= looks; ++i)
        look(contour.clock->frameAt(_length * i / looks));
    }
    Box box = all.value_or(Box{});
    // A straight line has a layer too.
    const PhVector2f less(std::max(1.0f - box.size().x(), 0.0f) * 0.5f,
                          std::max(1.0f - box.size().y(), 0.0f) * 0.5f);
    box.least = box.least - less;
    box.most = box.most + less;
    return box;
  }

  // As the keys of a Shape have it.
  static Numbers outlineOf(const Numbers &points, const Box &box, bool closed) {
    const PhVector2f size = box.size();
    std::vector<PhSplineKnot2f> knots;
    for (size_t i = 0; i + Value::kPoint <= points.size(); i += Value::kPoint) {
      const auto way = [&](size_t at) {
        return PhVector2f(static_cast<float>(points[i + at]) / size.x(),
                          -static_cast<float>(points[i + at + 1]) / size.y());
      };
      PhSplineKnot2f knot(
          {static_cast<float>(points[i] - box.least.x()) / size.x(),
           1.0f -
               static_cast<float>(points[i + 1] - box.least.y()) / size.y()});
      knot.inTangent = way(2);
      knot.outTangent = way(4);
      knots.push_back(knot);
    }
    while (knots.size() < 2)
      knots.push_back(knots.empty() ? PhSplineKnot2f(PhVector2f(0.5f, 0.5f))
                                    : PhSplineKnot2f(knots.back().position));
    PhSpline2f outline;
    outline.setInterpolation(PhSplineInterpolation::Bezier);
    outline.setClosed(closed);
    outline.setKnots(std::move(knots));
    // One around something has three points at least.
    while (closed && outline.knotCount() < 3)
      outline.splitSegment(0, 0.5f);
    auto shape = std::make_shared<PhVectorShape2d>();
    shape->setOutline(std::move(outline));
    return PhAnimationAdapterRegistry::find("VectorShape2d")
        ->numbersOf(PhVariant(std::move(shape)));
  }

  // ── Paints ─────────────────────────────────────────────────────────────

  Channels colorOf(const Paint &paint, const Clock *clock) const {
    return {of(paint.color, clock, 0, tintOf(0)),
            of(paint.color, clock, 1, tintOf(1)),
            of(paint.color, clock, 2, tintOf(2)),
            of(paint.opacity, clock, 0, 0.01)};
  }

  // Where a gradient is where the shape is. What is between the two may stretch
  // it: the circle of a radial one is an ellipse then.
  struct GradientPlace {
    PhVector2f start, end;        // as the file has them
    PhVector2f focus{0.0f, 0.0f}; // as the property has it
    float aspect = 1.0f;
  };
  static GradientPlace placeOf(const Paint &paint, double frame) {
    const auto f = [](double number) { return static_cast<float>(number); };
    const PhVectorTransform m = paint.back.at(frame);
    const auto turned = [&](const PhVector2f &p) {
      return PhVector2f(m[0] * p.x() + m[2] * p.y(),
                        m[1] * p.x() + m[3] * p.y());
    };
    const PhVector2f start(f(paint.start->at(frame, 0)),
                           f(paint.start->at(frame, 1)));
    const PhVector2f way(f(paint.end->at(frame, 0)) - start.x(),
                         f(paint.end->at(frame, 1)) - start.y());
    GradientPlace made;
    made.start = PhVectorTransforms::moved(m, start);
    made.end = made.start + turned(way);
    const float length = way.norm();
    const auto back = inverted(m);
    if (!(length > 0.0f) || !back)
      return made;
    if (paint.fill == Fill::Linear) {
      // What has one colour stays a line, and it goes across those.
      const PhVectorTransform &b = *back;
      const PhVector2f across(b[0] * way.x() + b[1] * way.y(),
                              b[2] * way.x() + b[3] * way.y());
      made.end = made.start + across * (length * length / across.squaredNorm());
      return made;
    }
    auto [axis, radii] = ellipseOf(m);
    const PhVector2f to = turned(way);
    if (keepsCircles(m))
      axis = to.normalized();
    else if (axis.dot(to) < 0.0f)
      axis = -axis;
    made.end = made.start + axis * (radii.x() * length);
    made.aspect = radii.y() / radii.x();
    const double turn = paint.beside->at(frame, 0) / kDegrees;
    const float c = f(std::cos(turn)), s = f(std::sin(turn));
    const PhVector2f focus = turned(
        PhVector2f(way.x() * c - way.y() * s, way.x() * s + way.y() * c) *
        (f(paint.away->at(frame, 0)) * 0.01f / length));
    // Its second number goes to the left, seen with Y up.
    made.focus = {focus.dot(axis) / radii.x(),
                  focus.dot(PhVector2f(axis.y(), -axis.x())) / radii.y()};
    return made;
  }

  // `gradient`: what the property is called on that component.
  void gradientOn(PhObject &on, const char *gradient, const Paint &paint,
                  const Box &box) {
    const Clock *clock = _now;
    const auto made = [this, count = paint.stopCount](const Numbers &from,
                                                      double opacity) {
      Numbers stops = Value::stopsOf(from, count);
      for (size_t i = 0; i < stops.size(); ++i)
        if (const size_t part = i % 5; part > 0)
          stops[i] *= part < 4 ? tintOf(part - 1) : opacity;
      return stops;
    };
    if (!paint.opacity->moves() && (clock->isSteady() || !paint.stops->moves()))
      setWhole(on, gradient,
               wholeKeys(*paint.stops, *clock, [&](const Numbers &stops) {
                 return made(stops, paint.opacity->at(0.0, 0) * 0.01);
               }));
    else
      setWhole(on, gradient,
               sampledKeys(
                   [&](double seconds) {
                     const double frame = clock->frameAt(seconds);
                     return made(paint.stops->at(frame),
                                 paint.opacity->at(frame, 0) * 0.01);
                   },
                   kFine));
    const double x = 1.0 / box.size().x(), y = 1.0 / box.size().y();
    const double left = -box.least.x() * x, low = 1.0 + box.least.y() * y;
    const auto placed = [&](auto number, double scale, double offset,
                            bool moves) {
      return by(
          [paint, clock, number, scale, offset](double seconds) {
            return offset +
                   scale * number(placeOf(paint, clock->frameAt(seconds)));
          },
          moves || paint.back.moves());
    };
    const bool isEven = !paint.back.moves() &&
                        (paint.back.isNone() || keepsCircles(paint.back.still));
    if (paint.back.isNone()) {
      drive(on, "gradientStart",
            {of(paint.start, clock, 0, x, left),
             of(paint.start, clock, 1, -y, low)});
      drive(
          on, "gradientEnd",
          {of(paint.end, clock, 0, x, left), of(paint.end, clock, 1, -y, low)});
    } else {
      using Of = const GradientPlace &;
      const bool starts = paint.start->moves(),
                 moves = starts || paint.end->moves();
      drive(on, "gradientStart",
            {placed([](Of at) { return at.start.x(); }, x, left, starts),
             placed([](Of at) { return at.start.y(); }, -y, low, starts)});
      drive(on, "gradientEnd",
            {placed([](Of at) { return at.end.x(); }, x, left, moves),
             placed([](Of at) { return at.end.y(); }, -y, low, moves)});
    }
    if (paint.fill != Fill::Radial)
      return;
    if (!isEven)
      drive(on, "gradientAspect",
            {placed([](const GradientPlace &at) { return at.aspect; }, 1.0, 0.0,
                    false)});
    if (!paint.away->moves() && paint.away->at(0.0, 0) == 0.0)
      return;
    if (isEven && !paint.beside->moves()) {
      const PhVectorTransform &m = paint.back.still;
      const double turn = paint.beside->at(0.0, 0) / kDegrees *
                          (m[0] * m[3] < m[1] * m[2] ? -1.0 : 1.0);
      drive(on, "gradientFocus",
            {of(paint.away, clock, 0, 0.01 * std::cos(turn)),
             of(paint.away, clock, 0, -0.01 * std::sin(turn))});
      return;
    }
    const bool moves = paint.away->moves() || paint.beside->moves() ||
                       paint.start->moves() || paint.end->moves();
    drive(on, "gradientFocus",
          {placed([](const GradientPlace &at) { return at.focus.x(); }, 1.0,
                  0.0, moves),
           placed([](const GradientPlace &at) { return at.focus.y(); }, 1.0,
                  0.0, moves)});
  }
  void paintFill(const Made &on, const Paint &paint) {
    on.shape->setFill(paint.fill);
    if (paint.fill == Fill::Solid)
      drive(*on.shape, "fillColor", colorOf(paint, _now));
    else
      gradientOn(*on.shape, "fillGradient", paint, on.box);
  }

  void paintLine(const Made &on, const Paint &paint) {
    if (paint.fill == Fill::Solid) {
      drive(*on.shape, "lineColor", colorOf(paint, _now));
      drawLine(*on.shape, paint);
      return;
    }
    auto *line = add<PhShapeLineLayerComponent>(*on.layer);
    line->setPaint(paint.fill);
    gradientOn(*line, "lineGradient", paint, on.box);
    drawLine(*line, paint);
  }

  // A length out there, as long as it is where the shape is.
  Channel sized(const Value *value, const Places &back) const {
    if (!back.moves())
      return of(value, _now, 0, scaleOf(back.still));
    return ::by([value, back, clock = _now](double seconds) {
      const double frame = clock->frameAt(seconds);
      return value->at(frame, 0) * scaleOf(back.at(frame));
    });
  }

  template <typename Line> void drawLine(Line &line, const Paint &paint) {
    using Cap = PhShapeLayerComponent::Cap;
    drive(line, "lineWidth", {sized(paint.width, paint.back)}, kPixels);
    line.setLineCap(paint.cap == 2   ? Cap::Round
                    : paint.cap == 3 ? Cap::Square
                                     : Cap::Flat);
    line.setLineJoin(joinOf(paint.join));
    line.setMiterLimit(static_cast<float>(paint.miter));
    if (paint.dashes.empty())
      return;
    const Value *dash = paint.dashes[0],
                *gap = paint.dashes[paint.dashes.size() > 1 ? 1 : 0];
    for (size_t i = 2; i < paint.dashes.size() * 2; ++i)
      if (paint.dashes[i % paint.dashes.size()]->at(0.0) !=
          (i % 2 ? gap : dash)->at(0.0)) {
        note("Of a line with several lengths of dashes only the first is "
             "kept.");
        break;
      }
    if (!gap->moves() && !(gap->at(0.0, 0) > 0.0))
      return;
    // One of no length is a dot, where its ends are drawn.
    if (!dash->moves() && !(dash->at(0.0, 0) > 0.0))
      line.setDash(1e-3f);
    else
      drive(line, "dash", {sized(dash, paint.back)}, kPixels);
    drive(line, "gap", {sized(gap, paint.back)}, kPixels);
    if (paint.dashOffset)
      drive(line, "dashOffset", {sized(paint.dashOffset, paint.back)}, kPixels);
  }
  static PhOutlines::Pen::Join joinOf(int64_t join) {
    using Join = PhOutlines::Pen::Join;
    return join == 2 ? Join::Round : join == 3 ? Join::Bevel : Join::Miter;
  }

  // ── Modifiers ──────────────────────────────────────────────────────────

  // The one nearest to the outline first. A part of another shape is not there
  // several times by itself.
  void modify(PhLayer &layer, const State &state, const Made &on,
              const std::vector<Contour> &contours, size_t index, bool isPart) {
    for (size_t i = state.modifiers.size(); i-- > 0;) {
      const Modifier &by = state.modifiers[i];
      switch (by.kind) {
      case Modifier::Kind::Trim:
        trim(layer, by, contours, index);
        break;
      case Modifier::Kind::Round: {
        auto *round = add<PhShapeRoundLayerComponent>(layer);
        round->setAlongSides(true);
        drive(*round, "radius", {sized(by.amount, by.back)}, kPixels);
        break;
      }
      case Modifier::Kind::Offset: {
        auto *offset = add<PhShapeOffsetLayerComponent>(layer);
        offset->setJoin(joinOf(by.join));
        offset->setMiterLimit(static_cast<float>(by.miter));
        drive(*offset, "amount", {sized(by.amount, by.back)}, kPixels);
        break;
      }
      case Modifier::Kind::Repeat:
        if (!isPart)
          repeat(layer, by, on.box);
        break;
      }
    }
  }

  void trim(PhLayer &layer, const Modifier &by,
            const std::vector<Contour> &contours, size_t index) {
    auto *made = add<PhShapeTrimLayerComponent>(layer);
    if (!by.inTurn || contours.size() < 2) {
      drive(*made, "start", {of(by.start, _now, 0, 0.01)});
      drive(*made, "end", {of(by.end, _now, 0, 0.01)});
      drive(*made, "offset", {of(by.offset, _now, 0, 1.0 / 360.0)});
      return;
    }
    // Its part of the length of them all.
    double before = 0.0, own = 0.0, all = 0.0;
    for (size_t i = 0; i < contours.size(); ++i) {
      const double length =
          lengthOf(pathOf(pointsAt(contours[i], _now->frameAt(0.0), false),
                          contours[i].isClosed()));
      if (i < index)
        before += length;
      if (i == index)
        own = length;
      all += length;
    }
    if (!(own > 0.0))
      return;
    const auto range = [by, clock = _now, before, own,
                        all](double seconds) -> std::pair<double, double> {
      const double frame = clock->frameAt(seconds);
      double start = std::clamp(by.start->at(frame, 0) * 0.01, 0.0, 1.0),
             end = std::clamp(by.end->at(frame, 0) * 0.01, 0.0, 1.0);
      if (start > end)
        std::swap(start, end);
      const double offset = by.offset->at(frame, 0) / 360.0;
      start += offset;
      end += offset;
      const double turns = std::floor(start);
      const auto within = [&](double at) {
        return std::clamp((at * all - before) / own, 0.0, 1.0);
      };
      const std::pair first{within(start - turns), within(end - turns)};
      if (first.second > first.first || end - turns <= 1.0)
        return first;
      return {within(start - turns - 1.0), within(end - turns - 1.0)};
    };
    const bool moves =
        by.start->moves() || by.end->moves() || by.offset->moves();
    drive(*made, "start",
          {Maker::by([range](double at) { return range(at).first; }, moves)});
    drive(*made, "end",
          {Maker::by([range](double at) { return range(at).second; }, moves)});
  }

  void repeat(PhLayer &layer, const Modifier &by, const Box &box) {
    auto *made = add<PhShapeRepeaterLayerComponent>(layer);
    made->setUnder(by.under);
    const Clock *clock = _now;
    drive(*made, "copies", {of(by.copies, clock)});
    drive(*made, "offset", {of(by.offset, clock)});
    // The other way round in a mirror.
    const PhVectorTransform first = by.back.at(clock->frameAt(0.0));
    const bool isMirrored = first[0] * first[3] < first[1] * first[2];
    drive(*made, "rotation",
          {of(by.step.turn, clock, 0, isMirrored ? 1.0 : -1.0)}, kPixels);
    drive(
        *made, "scale",
        {of(by.step.scale, clock, 0, 0.01), of(by.step.scale, clock, 1, 0.01)});
    drive(*made, "startOpacity", {of(by.startOpacity, clock, 0, 0.01)});
    drive(*made, "endOpacity", {of(by.endOpacity, clock, 0, 0.01)});
    // Where that is further in.
    const auto part = [&](const Value *value, size_t number, double scale,
                          double offset, bool isPlace) {
      if (by.back.isNone())
        return of(value, clock, number, scale, offset);
      return Maker::by(
          [value, clock, places = by.back, number, scale, offset,
           isPlace](double at) {
            const double frame = clock->frameAt(at);
            const PhVectorTransform back = places.at(frame);
            return offset + scale * (back[number] * value->at(frame, 0) +
                                     back[number + 2] * value->at(frame, 1) +
                                     (isPlace ? back[number + 4] : 0.0f));
          },
          value->moves() || by.back.moves());
    };
    if (by.step.place)
      drive(*made, "move",
            {part(by.step.place, 0, 1.0, 0.0, false),
             part(by.step.place, 1, -1.0, 0.0, false)},
            kPixels);
    else
      drive(*made, "move",
            {of(by.step.x, clock), of(by.step.y, clock, 0, -1.0)}, kPixels);
    const double x = 1.0 / box.size().x(), y = 1.0 / box.size().y();
    drive(*made, "anchor",
          {part(by.step.anchor, 0, x, -box.least.x() * x, true),
           part(by.step.anchor, 1, -y, 1.0 + box.least.y() * y, true)});
  }

  // ── Afterwards ─────────────────────────────────────────────────────────

  static bool isStill(const PhVector2f &a, float x, float y) {
    return std::abs(a.x() - x) < 1e-5f && std::abs(a.y() - y) < 1e-5f;
  }
  // The keys of a place, further on.
  void shift(PhLayer &layer, const PhVector2f &by) {
    layer.setPosition(layer.position() + by);
    const auto at = _trackOf.find(&layer);
    PhAnimationTrack *track =
        at == _trackOf.end() ? nullptr
                             : _tracks[at->second].clip.findTrack("position");
    if (!track)
      return;
    auto channels = track->channels();
    for (size_t i = 0; i < channels.size() && i < 2; ++i) {
      auto keys = channels[i].keys();
      for (PhKeyframe &key : keys)
        key.value += i == 0 ? by.x() : by.y();
      channels[i].setKeys(std::move(keys));
    }
    track->setChannels(std::move(channels));
  }

  // Leaves out layers with nothing in them, and makes one of two where one of
  // them does nothing by itself.
  void tidyAll(PhLayer &around) {
    for (size_t i = around.childCount(); i-- > 0;) {
      PhLayer *each = around.getChild(i);
      tidyAll(*each);
      if (each->childCount() == 0 && each->componentCount() == 0 &&
          !_held.contains(each)) {
        around.takeChild(each);
        forget(*each);
        continue;
      }
      while (PhLayer *one = foldedInto(around, *each, i))
        each = one;
    }
  }
  static bool isPicture(const PhLayer &layer) {
    return layer.getComponent<PhShapeLayerComponent>() ||
           layer.getComponent<PhTextLayerComponent>();
  }
  static bool hasPicture(const PhLayer &layer) {
    return isPicture(layer) ||
           std::ranges::any_of(layer.children(), [](const PhLayer *each) {
             return hasPicture(*each);
           });
  }
  void forget(PhLayer &layer) {
    if (const auto at = _trackOf.find(&layer); at != _trackOf.end()) {
      _tracks[at->second] = {};
      _trackOf.erase(at);
    }
    _times.erase(&layer);
  }
  bool hasAny(PhLayer &layer, std::initializer_list<const char *> properties) {
    return std::ranges::any_of(
        properties, [&](const char *each) { return hasKeys(layer, each); });
  }

  // The one that is there then in place of `outer` and the only one in it.
  PhLayer *foldedInto(PhLayer &around, PhLayer &outer, size_t index) {
    if (outer.childCount() != 1 || outer.componentCount() != 0 ||
        _held.contains(&outer))
      return nullptr;
    PhLayer &inner = *outer.getChild(0);
    const bool hasTime = _times.contains(&outer);
    if (_held.contains(&inner) || (hasTime && _times.contains(&inner)))
      return nullptr;
    const bool fades = outer.opacity() != 1.0f || hasKeys(outer, "opacity");
    if (fades && (inner.opacity() != 1.0f || hasKeys(inner, "opacity")))
      return nullptr;
    const bool isOuterStill = outer.rotation() == 0.0f &&
                              isStill(outer.scale(), 1.0f, 1.0f) &&
                              !hasAny(outer, {"position", "rotation", "scale"});
    const bool isInnerStill = inner.rotation() == 0.0f &&
                              isStill(inner.scale(), 1.0f, 1.0f) &&
                              !hasAny(inner, {"position", "rotation", "scale"});
    if (isOuterStill) {
      shift(inner, outer.position());
      carry(outer, inner, {"opacity"});
    } else if (inner.getComponent<PhTextLayerComponent>()) {
      // It keeps the place it grows from as it is written.
      if (hasAny(outer, {"rotation", "scale"}))
        return nullptr;
      const PhVector2f by = PhVectorTransforms::moved(
          placing({0.0f, 0.0f}, {0.0f, 0.0f}, outer.rotation(), outer.scale()),
          inner.position());
      inner.setPosition(outer.position());
      inner.setRotation(outer.rotation());
      inner.setScale(inner.scale().cwiseProduct(outer.scale()));
      carry(outer, inner, {"position", "opacity"});
      shift(inner, by);
    } else if (isInnerStill) {
      const PhVector2f by = inner.position();
      const bool isShape = inner.getComponent<PhShapeLayerComponent>();
      if (!isStill(by, 0.0f, 0.0f)) {
        if (isShape && hasKeys(inner, "size"))
          return nullptr;
        // It turns about a place beside its middle then.
        if (isShape)
          inner.setPivot({inner.pivot().x() - by.x() / inner.size().x(),
                          inner.pivot().y() - by.y() / inner.size().y()});
        for (size_t i = 0; i < inner.childCount(); ++i)
          shift(*inner.getChild(i), by);
      }
      inner.setPosition(outer.position());
      inner.setRotation(outer.rotation());
      inner.setScale(outer.scale());
      carry(outer, inner, {"position", "rotation", "scale", "opacity"});
    } else {
      return nullptr;
    }
    if (fades)
      inner.setOpacity(outer.opacity());
    inner.setName(outer.name());
    if (hasTime)
      _times[&inner] = std::move(_times[&outer]);
    PhLayer *there = &inner;
    auto taken = outer.takeChild(&inner);
    auto gone = around.takeChild(&outer);
    forget(outer);
    around.insertChildNode(std::move(taken), index);
    return there;
  }
  void carry(PhLayer &from, PhLayer &to,
             std::initializer_list<const char *> properties) {
    for (const char *property : properties) {
      const auto at = _trackOf.find(&from);
      if (at == _trackOf.end())
        return;
      PhAnimationTrack *track = _tracks[at->second].clip.findTrack(property);
      if (!track)
        continue;
      auto channels = track->channels();
      const std::string type = track->typeName();
      clipOf(to).track(property, type).setChannels(std::move(channels));
    }
  }

  static PhVectorTransform placesOf(const PhLayer &layer) {
    return placing({0.0f, 0.0f}, layer.position(), layer.rotation(),
                   layer.scale());
  }
  static Box rectOf(const PhLayer &layer) {
    const PhVector2f least(-layer.pivot().cwiseProduct(layer.size()));
    return {least, least + layer.size()};
  }
  static Box moved(const PhVectorTransform &m, const Box &box) {
    std::optional<Box> all;
    for (const float x : {box.least.x(), box.most.x()})
      for (const float y : {box.least.y(), box.most.y()}) {
        const PhVector2f at = PhVectorTransforms::moved(m, {x, y});
        include(all, at, at);
      }
    return *all;
  }

  // Layers without a picture of their own are as large as what is in them.
  void fitAll(PhLayer &around) {
    for (PhLayer *each : around.children()) {
      fitAll(*each);
      if (isPicture(*each))
        continue;
      std::optional<Box> all;
      for (const PhLayer *inner : each->children()) {
        const Box box = moved(placesOf(*inner), rectOf(*inner));
        include(all, box.least, box.most);
      }
      const Box box = all.value_or(Box{{-0.5f, -0.5f}, {0.5f, 0.5f}});
      const PhVector2f size(std::max(box.size().x(), 1.0f),
                            std::max(box.size().y(), 1.0f));
      each->setSize(size);
      each->setPivot({-box.least.x() / size.x(), -box.least.y() / size.y()});
    }
  }

  // What is faded and is more than one paint is so as one.
  void asOne(PhLayer &around) {
    for (PhLayer *each : around.children()) {
      asOne(*each);
      if (!each->isDrawnAsOne() && fades(*each) &&
          (paintsOf(*each) > 1 || !(isPicture(*each) || isFadedBelow(*each))))
        group(*each);
    }
  }
  bool fades(PhLayer &layer) {
    return layer.opacity() < 1.0f || hasKeys(layer, "opacity");
  }
  // A layer without a picture fades nothing in it unless they are one. Where
  // there is but one shape in it, that is faded in its place.
  bool isFadedBelow(PhLayer &layer) {
    PhLayer *one = &layer;
    while (!isPicture(*one)) {
      if (one->childCount() != 1)
        return false;
      one = one->getChild(0);
      if (one->isDrawnAsOne() || fades(*one))
        return false;
    }
    one->setOpacity(layer.opacity());
    carry(layer, *one, {"opacity"});
    if (hasKeys(layer, "opacity"))
      clipOf(layer).removeTrack("opacity");
    layer.setOpacity(1.0f);
    return true;
  }
  static size_t paintsOf(const PhLayer &layer) {
    size_t count = 0;
    if (const auto *shape = layer.getComponent<PhShapeLayerComponent>())
      count += (shape->fill() != Fill::None) + (shape->lineWidth() > 0.0f) +
               layer.getComponents<PhShapePartLayerComponent>().size() +
               layer.getComponents<PhShapeRepeaterLayerComponent>().size();
    if (const auto *text = layer.getComponent<PhTextLayerComponent>())
      count += 1 + (text->outlineWidth() > 0.0f);
    if (!layer.getComponent<PhShapeMergeLayerComponent>())
      for (const PhLayer *each : layer.children())
        count += std::max<size_t>(paintsOf(*each), 1);
    return count;
  }

  // The tint's own opacity is of all of it.
  void opaque(PhLayer &around) {
    const float opacity = std::clamp(_how.tint.a, 0.0f, 1.0f);
    if (opacity >= 1.0f)
      return;
    PhLayer *all = around.getChild(0);
    if (around.childCount() > 1 || all->opacity() < 1.0f ||
        hasKeys(*all, "opacity") ||
        all->getComponent<PhGroupLayerComponent>()) {
      const std::vector<PhLayer *> inner = around.children();
      all = layer(around, "Group");
      all->setPosition({0.0f, 0.0f});
      for (PhLayer *each : inner)
        all->addChild(around.takeChild(each));
      std::optional<Box> box;
      for (const PhLayer *each : all->children()) {
        const Box own = moved(placesOf(*each), rectOf(*each));
        include(box, own.least, own.most);
      }
      all->setSize(box->size());
      all->setPivot({-box->least.x() / box->size().x(),
                     -box->least.y() / box->size().y()});
    }
    all->setOpacity(opacity);
    if (paintsOf(*all) > 1)
      group(*all);
  }

  // Everything as it is at a moment.
  void show(double seconds) {
    for (Track &track : _tracks)
      if (track.object)
        for (const auto &sample : track.clip.sampleAll(seconds))
          track.object->setProperty(sample.path, sample.value);
    for (const auto &[layer, times] : _times)
      layer->setActive(std::ranges::any_of(times, [&](const auto &time) {
        return seconds >= time.first - 1e-6 && seconds < time.second - 1e-6;
      }));
  }

  // ── Pages ──────────────────────────────────────────────────────────────

  struct Page {
    PhLayer *layer = nullptr;
    PhVector2f corner; // the upper left one
    PhVector2f size;
    bool isLeft = false; // something in it goes past it
  };
  // A composition ends at its edges. Where anything is ever past them a matte
  // cuts it there.
  void cutPages() {
    // Layers that became one with another are no more.
    std::set<const PhLayer *> there;
    const auto collect = [&](const auto &self, const PhLayer &layer) -> void {
      there.insert(&layer);
      for (const PhLayer *each : layer.children())
        self(self, *each);
    };
    collect(collect, *_pages.front().layer);
    std::erase_if(
        _pages, [&](const Page &page) { return !there.contains(page.layer); });
    const int looks = static_cast<int>(
        std::clamp(std::ceil(_length * _rate), 1.0, double(kMostLooks)));
    const bool isStill =
        _tracks.empty() || std::ranges::none_of(_tracks, [](const Track &t) {
          return t.object != nullptr;
        });
    for (int i = 0; i <= (isStill ? 0 : looks); ++i) {
      if (i > 0)
        show(_length * i / looks);
      for (Page &page : _pages)
        if (!page.isLeft) {
          const Box all{{page.corner.x(), page.corner.y() - page.size.y()},
                        {page.corner.x() + page.size.x(), page.corner.y()}};
          for (const PhLayer *each : page.layer->children())
            page.isLeft |= leaves(*each, kIdentity, all);
        }
    }
    for (const Page &page : _pages) {
      if (!page.isLeft)
        continue;
      auto edge = std::make_unique<PhLayer>("Page");
      ++_layers;
      edge->setSize(page.size);
      edge->setPosition(page.corner + PhVector2f(page.size.x() * 0.5f,
                                                 page.size.y() * -0.5f));
      PhShapeLayerComponent *shape = shapeOn(*edge, Kind::Rectangle);
      shape->setFill(Fill::Solid);
      shape->setFillColor(PhColor::White);
      if (&page == &_pages.front()) {
        _made.page = std::move(edge);
        continue;
      }
      cut(*page.layer, *page.layer->addChild(std::move(edge)), Matte::Alpha);
    }
  }
  bool leaves(const PhLayer &layer, const PhVectorTransform &around,
              const Box &page) const {
    const PhVectorTransform m = joined(placesOf(layer), around);
    if (const auto *shape = layer.getComponent<PhShapeLayerComponent>()) {
      Box box = rectOf(layer);
      float width = shape->lineWidth();
      for (const auto *line : layer.getComponents<PhShapeLineLayerComponent>())
        width = std::max(width, line->lineWidth());
      if (const auto *offset =
              layer.getComponent<PhShapeOffsetLayerComponent>())
        width += std::max(offset->amount(), 0.0f) * 2.0f;
      const PhVector2f half(width * 0.5f, width * 0.5f);
      box = moved(m, {box.least - half, box.most + half});
      // What a text runs along is not seen itself.
      const bool isSeen =
          shape->fill() != Fill::None || width > 0.0f ||
          !layer.getComponents<PhShapePartLayerComponent>().empty();
      if (isSeen && (layer.getComponent<PhShapeRepeaterLayerComponent>() ||
                     box.least.x() < page.least.x() - 0.5f ||
                     box.least.y() < page.least.y() - 0.5f ||
                     box.most.x() > page.most.x() + 0.5f ||
                     box.most.y() > page.most.y() + 0.5f))
        return true;
    } else if (const auto *text = layer.getComponent<PhTextLayerComponent>()) {
      const Box own = rectOf(layer);
      const PhVector2f half(text->outlineWidth() * 0.5f,
                            text->outlineWidth() * 0.5f);
      const Box box = moved(m, {own.least - half, own.most + half});
      if (layer.getComponent<PhTextAnimatorLayerComponent>() ||
          layer.getComponent<PhTextPathLayerComponent>() ||
          box.least.x() < page.least.x() - 0.5f ||
          box.least.y() < page.least.y() - 0.5f ||
          box.most.x() > page.most.x() + 0.5f ||
          box.most.y() > page.most.y() + 0.5f)
        return true;
    } else if (layer.getComponent<PhBlurLayerComponent>()) {
      return true;
    }
    if (layer.getComponent<PhShapeMergeLayerComponent>())
      return false;
    return std::ranges::any_of(layer.children(), [&](const PhLayer *each) {
      return leaves(*each, m, page);
    });
  }

  // ── The timeline ───────────────────────────────────────────────────────

  void timeline() {
    PhTimeline &made = _made.timeline;
    // As the layers are listed: the uppermost first.
    std::vector<const PhLayer *> order;
    const auto collect = [&](const auto &self, const PhLayer &layer) -> void {
      order.push_back(&layer);
      for (size_t i = layer.childCount(); i-- > 0;)
        self(self, *layer.getChild(i));
    };
    collect(collect, *_pages.front().layer);
    std::map<const PhLayer *, std::vector<Track *>> byLayer;
    for (Track &track : _tracks)
      if (track.object && !track.clip.tracks().empty())
        byLayer[track.layer].push_back(&track);
    for (const PhLayer *layer : order) {
      if (const auto times = _times.find(const_cast<PhLayer *>(layer));
          times != _times.end()) {
        auto &track =
            made.addTrack(PhTimelineTrackKind::Activation, layer->name());
        for (const auto &[from, to] : times->second) {
          PhTimelineClip &clip = track.clips.emplace_back();
          clip.start = from;
          // The next one begins with its frame, and this one is over then.
          clip.duration = to - from - 1e-6;
          clip.reference = layer->id();
        }
        // One that is never there.
        if (times->second.empty()) {
          PhTimelineClip &clip = track.clips.emplace_back();
          clip.start = _length + 1.0;
          clip.duration = 1.0;
          clip.reference = layer->id();
        }
      }
      const auto tracks = byLayer.find(layer);
      if (tracks == byLayer.end())
        continue;
      for (Track *track : tracks->second) {
        auto &lane =
            made.addTrack(PhTimelineTrackKind::Animation, layer->name());
        lane.target = track->object->id();
        PhTimelineClip &clip = lane.clips.emplace_back();
        clip.duration = _length;
        clip.animation = std::move(track->clip);
        clip.animation.setDuration(_length);
        track->clip = clip.animation;
      }
    }
    if (made.tracks().empty())
      return;
    made.setDuration(_length);
    const PhFrameRatio ratio = phFrameRatioFromFps(_rate);
    if (const PhFrameRate rate =
            phFrameRateFromRatio(ratio.numerator, ratio.denominator);
        rate != PhFrameRate::Fps_Custom)
      made.setFrameRate(rate);
  }

  void markers(double first) {
    if (_made.timeline.tracks().empty())
      return;
    std::vector<PhTimelineClip> clips;
    for (const PhArchive &marker : _file["markers"].elements()) {
      PhTimelineClip clip;
      clip.reference = marker.value("cm", "");
      clip.start = (marker["tm"].asDouble() - first) / _rate;
      clip.duration = std::max(marker["dr"].asDouble() / _rate, 0.0);
      if (!clip.reference.empty() && clip.start >= 0.0 &&
          clip.start < _length && clips.size() < 10000)
        clips.push_back(std::move(clip));
    }
    if (!clips.empty())
      _made.timeline.addTrack(PhTimelineTrackKind::Marker, "Markers").clips =
          std::move(clips);
  }

  const PhArchive &_file;
  const PhLottieLayers::How &_how;
  PhLottieLayers::Made _made;
  double _rate = 0.0, _length = 0.0; // frames a second, seconds
  int _left = kMostParts;
  size_t _layers = 0, _numbers = 0;
  bool _isMatte = false; // keeps its own colours

  // These stay where they are.
  std::deque<Value> _values;
  std::deque<Clock> _clocks;
  const Clock *_now = nullptr; // of what is being made

  std::map<std::string, Font> _fonts;     // by what the file calls them
  std::map<std::string, Font> _installed; // by family and style
  std::map<std::pair<char32_t, int>, Font> _spares; // for a letter, so heavy
  std::map<std::string, std::map<char32_t, double>> _widths;
  std::vector<const PhArchive *> _inside; // compositions around this one
  std::vector<Track> _tracks;
  std::map<const PhObject *, size_t> _trackOf;
  std::map<PhLayer *, std::vector<std::pair<double, double>>> _times;
  std::set<const PhLayer *> _held; // that have to stay
  std::vector<Page> _pages;        // the first is all of it
};

} // namespace

PhLottieLayers::Made PhLottieLayers::make(std::string_view json,
                                          const How &how) {
  const PhArchive file = PhArchive::fromJson(json);
  if (!file.isObject())
    return {};
  return Maker(file, how).make();
}
