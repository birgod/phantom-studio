#include "render/PhVectorCanvas2d.hpp"

#include "core/PhImage.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace {

using Canvas = PhVectorCanvas2d;
using PhVectorTransforms::joined;

// As PhVectorTransforms has it. ⚠️ Here for the compiler to put it in place: it
// is most of what a curve takes, and a call of its own each time took longer
// than the rest.
inline PhVector2f moved(const PhVectorTransform &m, const PhVector2f &p) {
  return {m[0] * p.x() + m[2] * p.y() + m[4],
          m[1] * p.x() + m[3] * p.y() + m[5]};
}
constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kTolerance = 0.05f; // of a pixel
// Pictures' worth of layers a pass may show before it is broken off: until it
// is drawn, all of them are held.
constexpr float kMostHeld = 2.0f;
// Corners of a whole picture, 8 bytes each: what would go past it is left out,
// or a file with silly numbers could take all the memory there is.
constexpr size_t kMostCorners = size_t{1} << 23;
// Points of one path: past them its curves are lines.
constexpr size_t kMostPoints = size_t{1} << 21;

// What is covered, not yet in whole pixels.
struct Bounds {
  float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
  void add(const PhVector2f &p) {
    x0 = std::min(x0, p.x()), y0 = std::min(y0, p.y());
    x1 = std::max(x1, p.x()), y1 = std::max(y1, p.y());
  }
  void add(float left, float top, float right, float bottom) {
    x0 = std::min(x0, left), y0 = std::min(y0, top);
    x1 = std::max(x1, right), y1 = std::max(y1, bottom);
  }
  // Cut to the picture first: a number may be too large for a whole one.
  Canvas::Box pixels(const Canvas::Box &whole) const {
    if (!(x1 >= x0 && y1 >= y0))
      return {};
    const auto at = [](float value, int most) {
      return static_cast<int>(
          std::clamp(value, 0.0f, static_cast<float>(most)));
    };
    return {at(std::floor(x0), whole.x1), at(std::floor(y0), whole.y1),
            at(std::ceil(x1), whole.x1), at(std::ceil(y1), whole.y1)};
  }
};

// One line of a path, and which of its points are corners: the others lie on
// a curve, where a pen turns without a join to be seen.
struct Line {
  std::vector<PhVector2f> points;
  std::vector<uint8_t> corners;
  bool closed = false;
  void add(const PhVector2f &p, bool corner) {
    points.push_back(p);
    corners.push_back(corner);
  }
  void clear() {
    points.clear();
    corners.clear();
  }
  // For so many more, and more again after them.
  void makeRoom(size_t count) {
    const size_t needed = points.size() + count;
    if (needed <= points.capacity())
      return;
    const size_t room = std::max({needed, points.capacity() * 2, size_t{64}});
    points.reserve(room);
    corners.reserve(room);
  }
};

template <typename Done>
void flatten(const Canvas::Path &path, const Canvas::Transform &m,
             float tolerance, Done done) {
  Line line;
  PhVector2f start{0.0f, 0.0f};
  size_t next = 0, made = 0;
  const auto end = [&](bool closed) {
    line.closed = closed;
    if (!line.points.empty())
      done(std::as_const(line));
    line.clear();
  };
  const auto begun = [&] {
    if (line.points.empty())
      line.add(start, true);
  };
  using Step = Canvas::Path::Step;
  for (const Step step : path.steps) {
    const size_t takes = step == Step::Cubic ? 3 : step == Step::Close ? 0 : 1;
    if (next + takes > path.points.size())
      break;
    switch (step) {
    case Step::Move:
      end(false);
      start = moved(m, path.points[next]);
      line.add(start, true);
      break;
    case Step::Line:
      begun();
      line.add(moved(m, path.points[next]), true);
      break;
    case Step::Cubic: {
      begun();
      const PhVector2f a = line.points.back(), b = moved(m, path.points[next]),
                       c = moved(m, path.points[next + 1]),
                       d = moved(m, path.points[next + 2]);
      const float bend =
          std::max((a - 2.0f * b + c).norm(), (b - 2.0f * c + d).norm());
      const float needed = std::ceil(std::sqrt(0.75f * bend / tolerance));
      const int steps = std::isfinite(needed) && made < kMostPoints
                            ? static_cast<int>(std::clamp(needed, 1.0f, 256.0f))
                            : 1;
      made += static_cast<size_t>(steps);
      line.makeRoom(static_cast<size_t>(steps));
      for (int i = 1; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const float u = 1.0f - t;
        line.add(u * u * u * a + 3.0f * u * u * t * b + 3.0f * u * t * t * c +
                     t * t * t * d,
                 i == steps);
      }
      break;
    }
    case Step::Close:
      end(true);
      break;
    }
    next += takes;
  }
  end(false);
}

// Triangles from the first point of each line: they go round a place as often
// as the line does, and the stencil counts.
Canvas::Triangles fan(const Canvas::Path &path, const Canvas::Transform &m,
                      std::vector<PhVector2f> &corners, Bounds &bounds) {
  const auto first = static_cast<uint32_t>(corners.size());
  flatten(path, m, kTolerance, [&](const Line &line) {
    const auto &p = line.points;
    for (const PhVector2f &each : p)
      bounds.add(each);
    if (corners.capacity() - corners.size() < p.size() * 3)
      corners.reserve(std::max(corners.size() + p.size() * 3,
                               corners.capacity() + corners.capacity() / 2));
    for (size_t i = 1; i + 1 < p.size() && corners.size() < kMostCorners; ++i) {
      // ⚠️ Not those without an area, as the last one of a line that ends where
      // it began: Mesa's llvmpipe draws nothing at all of a rectangle that has
      // one with it (an "I" of most fonts).
      const PhVector2f to = p[i] - p[0], on = p[i + 1] - p[0];
      if (to.x() * on.y() != to.y() * on.x())
        corners.insert(corners.end(), {p[0], p[i], p[i + 1]});
    }
  });
  return {first, static_cast<uint32_t>(corners.size()) - first};
}

// What a pen covers, in pieces that lie over one another. The pen is in the
// path's own places: one that is stretched draws a line stretched.
class Stroker {
public:
  Stroker(const Canvas::Transform &m, const Canvas::Pen &pen, float half,
          std::vector<PhVector2f> &corners, Bounds &bounds)
      : _m(m), _pen(pen), _half(half), _corners(corners), _bounds(bounds),
        _used(corners.size()) {}
  ~Stroker() { _corners.resize(_used); }
  Stroker(const Stroker &) = delete;
  Stroker &operator=(const Stroker &) = delete;

  void setRoundStep(float tolerance) {
    _step =
        2.0f * std::acos(std::clamp(1.0f - tolerance / _half, 0.0f, 0.999f));
  }

  void dashed(const Line &line) {
    float whole = 0.0f;
    for (const float each : _pen.dashes)
      whole += std::max(each, 0.0f);
    float total = 0.0f;
    for (size_t i = 0; i + 1 < line.points.size(); ++i)
      total += (line.points[i + 1] - line.points[i]).norm();
    // Nobody sees dashes this small, and they would take forever.
    const auto each = static_cast<float>(_pen.dashes.size());
    if (!(whole * kMostDashes > total * each) || !std::isfinite(whole)) {
      draw(line);
      return;
    }
    // An odd number of them goes twice, to be drawn and left out in turn.
    const size_t given = _pen.dashes.size(), count = given * (1 + given % 2);
    whole *= static_cast<float>(count / given);
    const auto length = [&](size_t i) {
      return std::max(_pen.dashes[i % given], 0.0f);
    };
    float at = std::fmod(_pen.dashOffset, whole);
    if (!std::isfinite(at))
      at = 0.0f;
    if (at < 0.0f)
      at += whole;
    size_t index = 0;
    while (at > 0.0f && at >= length(index)) {
      at -= length(index);
      index = (index + 1) % count;
    }
    float left = length(index) - at;

    Line all = line, piece;
    if (all.closed)
      all.add(all.points.front(), true);
    if (index % 2 == 0)
      piece.add(all.points.front(), true);
    for (size_t i = 0; i + 1 < all.points.size(); ++i) {
      const PhVector2f from = all.points[i], to = all.points[i + 1];
      const float side = (to - from).norm();
      float gone = 0.0f;
      while (side - gone > left) {
        gone += left;
        const PhVector2f cut = from + (to - from) * (gone / side);
        if (index % 2 == 0) {
          piece.add(cut, true);
          draw(piece);
          piece.clear();
        } else {
          piece.clear();
          piece.add(cut, true);
        }
        index = (index + 1) % count;
        // Of no length it is a dot, but the line has to go on all the same.
        left = std::max(length(index), total / kMostDashes);
      }
      left -= side - gone;
      if (index % 2 == 0)
        piece.add(to, all.corners[i + 1]);
    }
    if (index % 2 == 0 && piece.points.size() > 1)
      draw(piece);
  }

private:
  using Join = PhOutlines::Pen::Join;
  using Cap = PhOutlines::Pen::Cap;
  static constexpr float kMostDashes = 8000.0f; // along a line

  void put(const PhVector2f &a, const PhVector2f &b, const PhVector2f &c) {
    for (const PhVector2f *each : {&a, &b, &c}) {
      const PhVector2f p = moved(_m, *each);
      _bounds.add(p);
      _corners[_used++] = p;
    }
  }
  // ⚠️ A curve is many of these, and they are worked out number by number: what
  // is written as two and read as one right after holds the processor up, and
  // that was most of the time a line took.
  static PhVector2f wayFrom(const PhVector2f &a, const PhVector2f &b) {
    const float x = b.x() - a.x(), y = b.y() - a.y();
    const float length = std::sqrt(x * x + y * y);
    return length > 0.0f ? PhVector2f(x / length, y / length)
                         : PhVector2f(x, y);
  }
  // As wide as the pen, from `a` to `b`.
  void putSide(const PhVector2f &a, const PhVector2f &b,
               const PhVector2f &along) {
    const float ax = _m[0] * a.x() + _m[2] * a.y() + _m[4],
                ay = _m[1] * a.x() + _m[3] * a.y() + _m[5],
                bx = _m[0] * b.x() + _m[2] * b.y() + _m[4],
                by = _m[1] * b.x() + _m[3] * b.y() + _m[5];
    const float outX = -along.y() * _half, outY = along.x() * _half;
    const float x = _m[0] * outX + _m[2] * outY,
                y = _m[1] * outX + _m[3] * outY;
    PhVector2f *to = _corners.data() + _used;
    const auto put = [&](size_t at, float cornerX, float cornerY) {
      to[at].x() = cornerX;
      to[at].y() = cornerY;
    };
    put(0, ax + x, ay + y);
    put(1, bx + x, by + y);
    put(2, bx - x, by - y);
    put(3, ax + x, ay + y);
    put(4, bx - x, by - y);
    put(5, ax - x, ay - y);
    _used += 6;
    const float wide = std::abs(x), high = std::abs(y);
    _bounds.add(std::min(ax, bx) - wide, std::min(ay, by) - high,
                std::max(ax, bx) + wide, std::max(ay, by) + high);
  }
  // What is open between two sides on the outside of a turn. Within the bounds
  // of both.
  void putTurn(const PhVector2f &at, const PhVector2f &a, const PhVector2f &b) {
    const float x = _m[0] * at.x() + _m[2] * at.y() + _m[4],
                y = _m[1] * at.x() + _m[3] * at.y() + _m[5];
    PhVector2f *to = _corners.data() + _used;
    to[0].x() = x;
    to[0].y() = y;
    to[1].x() = x + _m[0] * a.x() + _m[2] * a.y();
    to[1].y() = y + _m[1] * a.x() + _m[3] * a.y();
    to[2].x() = x + _m[0] * b.x() + _m[2] * b.y();
    to[2].y() = y + _m[1] * b.x() + _m[3] * b.y();
    _used += 3;
  }
  // Before so many are put: asked once for a whole line, and not each time.
  void makeRoom(size_t triangles) {
    if (const size_t needed = _used + triangles * 3; needed > _corners.size())
      _corners.resize(needed);
  }

  void round(const PhVector2f &at, float from, float to) {
    const int n =
        std::max(static_cast<int>(std::ceil(std::abs(to - from) / _step)), 1);
    const auto on = [&](int i) {
      const float a =
          from + (to - from) * static_cast<float>(i) / static_cast<float>(n);
      return PhVector2f(at.x() + std::cos(a) * _half,
                        at.y() + std::sin(a) * _half);
    };
    makeRoom(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i)
      put(at, on(i), on(i + 1));
  }

  void draw(const Line &raw) {
    if (_used > kMostCorners)
      return;
    // Without points that lie on the one before: they have no direction.
    Line &line = _line;
    line.clear();
    line.makeRoom(raw.points.size());
    for (size_t i = 0; i < raw.points.size(); ++i)
      if (line.points.empty() ||
          (raw.points[i] - line.points.back()).norm() > _half * 1e-5f)
        line.add(raw.points[i], raw.corners[i]);
      else if (raw.corners[i])
        line.corners.back() = true;
    auto &p = line.points;
    if (raw.closed && p.size() > 1 &&
        (p.front() - p.back()).norm() <= _half * 1e-5f) {
      p.pop_back();
      line.corners.pop_back();
    }
    if (p.size() < 2) {
      if (!p.empty())
        dot(p.front());
      return;
    }
    const size_t n = p.size(), sides = raw.closed ? n : n - 1;
    auto &along = _along;
    along.resize(sides);
    for (size_t i = 0; i < sides; ++i)
      along[i] = wayFrom(p[i], p[i + 1 < n ? i + 1 : 0]);
    makeRoom(sides * 2);
    for (size_t i = 0; i < sides; ++i) {
      PhVector2f a = p[i], b = p[i + 1 < n ? i + 1 : 0];
      if (!raw.closed && _pen.cap == Cap::Square) {
        if (i == 0)
          a -= along[i] * _half;
        if (i + 1 == sides)
          b += along[i] * _half;
      }
      putSide(a, b, along[i]);
    }
    if (!raw.closed && _pen.cap == Cap::Round) {
      const float a = std::atan2(along.front().y(), along.front().x());
      const float b = std::atan2(along.back().y(), along.back().x());
      round(p.front(), a + kPi * 0.5f, a + kPi * 1.5f);
      round(p.back(), b - kPi * 0.5f, b + kPi * 0.5f);
    }
    for (size_t i = raw.closed ? 0 : 1; i < (raw.closed ? n : n - 1); ++i)
      join(p[i], along[i > 0 ? i - 1 : sides - 1], along[i], line.corners[i]);
  }

  // A line of no length has only its ends.
  void dot(const PhVector2f &at) {
    if (_pen.cap == Cap::Round) {
      round(at, 0.0f, 2.0f * kPi);
    } else if (_pen.cap == Cap::Square) {
      const PhVector2f x(_half, 0.0f), y(0.0f, _half);
      makeRoom(2);
      put(at - x - y, at + x - y, at + x + y);
      put(at - x - y, at + x + y, at - x + y);
    }
  }

  void join(const PhVector2f &at, const PhVector2f &in, const PhVector2f &out,
            bool corner) {
    const float turn = in.x() * out.y() - in.y() * out.x();
    const float straight = in.dot(out);
    if (std::abs(turn) < 1e-6f && straight > 0.0f)
      return;
    const float side = (turn > 0.0f ? -1.0f : 1.0f) * _half; // the outer one
    const PhVector2f a(-in.y() * side, in.x() * side);
    const PhVector2f b(-out.y() * side, out.x() * side);
    if (corner && _pen.join == Join::Round) {
      const float from = std::atan2(a.y(), a.x());
      // To the same side where it turns right back, and has none.
      const float by = std::atan2(std::abs(turn), straight);
      round(at, from, from + (turn > 0.0f ? by : -by));
      return;
    }
    makeRoom(2);
    putTurn(at, a, b);
    if (!corner || _pen.join != Join::Miter)
      return;
    const float half = std::sqrt(std::max((1.0f + straight) * 0.5f, 0.0f));
    if (half > 1e-3f && half * _pen.miterLimit >= 1.0f)
      put(at + a, at + (a + b).normalized() * (_half / half), at + b);
  }

  const Canvas::Transform &_m;
  const Canvas::Pen &_pen;
  float _half;
  float _step = 0.1f;
  // With the room that was made; what is put goes on from `_used`.
  std::vector<PhVector2f> &_corners;
  Bounds &_bounds;
  size_t _used;
  Line _line; // of draw(), to keep their memory
  std::vector<PhVector2f> _along;
};

// Whether a path is a rectangle of whole pixels, which needs no stencil. One
// between two pixels has soft edges.
bool isPixels(const Canvas::Path &path, const Canvas::Transform &m,
              const Canvas::Box &whole, Canvas::Box &box) {
  using Step = Canvas::Path::Step;
  int lines = 0;
  bool simple = true, closed = false;
  std::array<PhVector2f, 5> p;
  if (path.points.size() != 4 && path.points.size() != 5)
    return false;
  for (size_t i = 0; i < path.steps.size(); ++i) {
    simple &= path.steps[i] != Step::Cubic;
    simple &= (path.steps[i] == Step::Move) == (i == 0) && !closed;
    closed |= path.steps[i] == Step::Close;
    lines += path.steps[i] == Step::Line;
  }
  if (!simple || lines + 1 != static_cast<int>(path.points.size()))
    return false;
  Bounds bounds;
  for (size_t i = 0; i < path.points.size(); ++i)
    bounds.add(p[i] = moved(m, path.points[i]));
  const auto same = [](float a, float b) { return std::abs(a - b) < 1e-3f; };
  if (path.points.size() == 5 &&
      !(same(p[0].x(), p[4].x()) && same(p[0].y(), p[4].y())))
    return false;
  for (size_t i = 0; i < 4; ++i) {
    const PhVector2f &a = p[i], &b = p[(i + 1) % 4], &c = p[(i + 2) % 4];
    if (!(same(a.x(), b.x()) && same(b.y(), c.y())) &&
        !(same(a.y(), b.y()) && same(b.x(), c.x())))
      return false;
  }
  for (float *edge : {&bounds.x0, &bounds.y0, &bounds.x1, &bounds.y1}) {
    if (!same(*edge, std::round(*edge)))
      return false;
    *edge = std::round(*edge);
  }
  box = bounds.pixels(whole);
  return true;
}

} // namespace

// ── Canvas ────────────────────────────────────────────────────────────────

PhVectorCanvas2d::Box PhVectorCanvas2d::Box::cut(const Box &other) const {
  Box box{std::max(x0, other.x0), std::max(y0, other.y0),
          std::min(x1, other.x1), std::min(y1, other.y1)};
  return box.empty() ? Box{} : box;
}

PhVectorCanvas2d::Box PhVectorCanvas2d::Box::with(const Box &other) const {
  if (empty())
    return other;
  if (other.empty())
    return *this;
  return {std::min(x0, other.x0), std::min(y0, other.y0),
          std::max(x1, other.x1), std::max(y1, other.y1)};
}

PhVectorCanvas2d::PhVectorCanvas2d(int width, int height, Terms terms) {
  reset(width, height, terms);
}

void PhVectorCanvas2d::reset(int width, int height, Terms terms) {
  _terms = terms;
  _width = std::max(width, 0);
  _height = std::max(height, 0);
  _passes.clear();
  _corners.clear();
  _gradients.clear();
  _clips.assign(1, {});
  _open.clear();
  _open.push_back({{}, {{whole(), 0}}});
}

bool PhVectorCanvas2d::color(Op &op, const Transform &transform,
                             const Paint &paint, float opacity) {
  opacity = std::clamp(opacity * paint.opacity, 0.0f, 1.0f);
  op.blend = paint.blend;
  if (_corners.size() > kMostCorners)
    return false;
  if (paint.image
          ? !paint.image->isValid()
          : paint.kind == PhVectorPaint::Kind::Solid || paint.stops.empty()) {
    const PhColor &c = paint.color;
    const float a = std::clamp(c.a, 0.0f, 1.0f) * opacity;
    const auto held = [&](float signal) {
      return _terms == Terms::Signal ? signal
                                     : std::pow(std::max(signal, 0.0f), 2.2f);
    };
    op.color = {held(c.r) * a, held(c.g) * a, held(c.b) * a, a};
    return a > 0.0f;
  }
  const auto back = PhVectorTransforms::inverted(transform);
  if (!(opacity > 0.0f) || !back)
    return false;
  Gradient gradient{joined(*back, paint.toGradient), paint};
  gradient.paint.opacity = opacity;
  op.gradient = static_cast<int>(_gradients.size());
  _gradients.push_back(std::move(gradient));
  return true;
}

void PhVectorCanvas2d::add(Op op, const Box &box) {
  const Cut &cut = _open.back().cuts.back();
  op.box = box.cut(cut.box);
  op.clip = cut.clip;
  if (op.box.empty())
    return;
  Pass &pass = _open.back().pass;
  pass.box = pass.box.with(op.box);
  pass.ops.push_back(std::move(op));
}

int PhVectorCanvas2d::halvings(int width, int height) const {
  int halved = 0;
  const auto fits = [&](int all, int part) {
    const int round = (1 << (halved + 1)) - 1;
    return ((all + round) >> (halved + 1)) >= part;
  };
  while (halved < 3 && fits(_width, width) && fits(_height, height))
    ++halved;
  return halved;
}

float PhVectorCanvas2d::worth(int pass) const {
  const Box &box = _passes[static_cast<size_t>(pass)].box;
  return 1.0f /
         static_cast<float>(1 << (2 * halvings(box.width(), box.height())));
}

// Ends the pass that is being drawn on, and begins another one that shows it
// first and goes on. Gives the ended one.
int PhVectorCanvas2d::goOn() {
  const int ended = static_cast<int>(_passes.size());
  Open &open = _open.back();
  Op before;
  before.kind = Op::Kind::Show;
  before.layer = ended;
  before.box = open.pass.box;
  _passes.push_back(std::move(open.pass));
  open.pass = {};
  open.pass.box = before.box;
  open.pass.ops.push_back(std::move(before));
  open.held = worth(ended);
  return ended;
}

void PhVectorCanvas2d::fill(const Path &path, const Transform &transform,
                            const Paint &paint, PhOutlines::Rule rule) {
  Op op;
  if (!color(op, transform, paint, 1.0f))
    return;
  Bounds bounds;
  op.path = fan(path, transform, _corners, bounds);
  op.evenOdd = rule == PhOutlines::Rule::EvenOdd;
  if (op.path.count)
    add(std::move(op), bounds.pixels(whole()));
}

void PhVectorCanvas2d::stroke(const Path &path, const Transform &transform,
                              const Pen &pen, const Paint &paint) {
  const float scale = std::sqrt(
      std::abs(transform[0] * transform[3] - transform[1] * transform[2]));
  if (!(pen.width > 0.0f) || !(scale > 1e-6f) || !std::isfinite(scale))
    return;
  // One thinner than a pixel would be missed by some of its samples and look
  // broken: it is a pixel wide instead, and as much fainter.
  const float width = std::max(pen.width, 1.0f / scale);
  Op op;
  op.kind = Op::Kind::Stroke;
  if (!color(op, transform, paint, pen.width / width))
    return;
  const float tolerance = kTolerance / scale;
  const auto first = static_cast<uint32_t>(_corners.size());
  Bounds bounds;
  {
    Stroker stroker(transform, pen, width * 0.5f, _corners, bounds);
    stroker.setRoundStep(tolerance);
    flatten(path, kIdentity, tolerance,
            [&](const Line &line) { stroker.dashed(line); });
  }
  op.path = {first, static_cast<uint32_t>(_corners.size()) - first};
  if (op.path.count)
    add(std::move(op), bounds.pixels(whole()));
}

void PhVectorCanvas2d::drawImage(std::shared_ptr<const PhImage> image,
                                 const Transform &transform, float opacity) {
  if (!image || !image->isValid())
    return;
  const auto width = static_cast<float>(image->width()),
             height = static_cast<float>(image->height());
  Paint paint;
  paint.image = std::move(image);
  paint.toGradient = {1.0f / width, 0.0f, 0.0f, 1.0f / height, 0.0f, 0.0f};
  paint.opacity = opacity;
  fill(Path::rect(0.0f, 0.0f, width, height), transform, paint);
}

void PhVectorCanvas2d::pushClip(const Path &path, const Transform &transform,
                                PhOutlines::Rule rule) {
  Cut cut = _open.back().cuts.back();
  if (Box box; isPixels(path, transform, whole(), box)) {
    cut.box = cut.box.cut(box);
  } else {
    Bounds bounds;
    ClipPath clip;
    clip.path = fan(path, transform, _corners, bounds);
    clip.evenOdd = rule == PhOutlines::Rule::EvenOdd;
    cut.box = cut.box.cut(bounds.pixels(whole()));
    auto clips = _clips[static_cast<size_t>(cut.clip)];
    clips.push_back(clip);
    cut.clip = static_cast<int>(_clips.size());
    _clips.push_back(std::move(clips));
  }
  _open.back().cuts.push_back(cut);
}

void PhVectorCanvas2d::popClip() {
  if (_open.back().cuts.size() > 1)
    _open.back().cuts.pop_back();
}

void PhVectorCanvas2d::beginLayer() { _open.push_back({{}, {{whole(), 0}}}); }

int PhVectorCanvas2d::endLayer() {
  if (_open.size() < 2)
    return -1;
  _passes.push_back(std::move(_open.back().pass));
  _open.pop_back();
  return static_cast<int>(_passes.size()) - 1;
}

int PhVectorCanvas2d::blur(int layer, const PhVector2f &sigma) {
  if (layer < 0 || layer >= static_cast<int>(_passes.size()) ||
      !(sigma.x() > 0.05f || sigma.y() > 0.05f))
    return layer;
  Pass pass;
  pass.blurOf = layer;
  pass.sigma = {std::max(sigma.x(), 0.0f), std::max(sigma.y(), 0.0f)};
  if (const Box &box = _passes[static_cast<size_t>(layer)].box; !box.empty()) {
    const auto reach = [](float s) {
      return static_cast<int>(std::ceil(std::min(s * 3.0f, 100000.0f)));
    };
    const int x = reach(pass.sigma.x()), y = reach(pass.sigma.y());
    pass.box = Box{box.x0 - x, box.y0 - y, box.x1 + x, box.y1 + y}.cut(whole());
  }
  _passes.push_back(std::move(pass));
  return static_cast<int>(_passes.size()) - 1;
}

bool PhVectorCanvas2d::blendsInPlace(Blend blend, Terms terms) {
  if (blend == Blend::Normal || blend == Blend::Add)
    return true;
  // The GPU would work them out on the light.
  return terms == Terms::Signal &&
         (blend == Blend::Screen || blend == Blend::Exclusion);
}

void PhVectorCanvas2d::show(int layer, const Show &how) {
  const int made = static_cast<int>(_passes.size());
  if (layer < 0 || layer >= made || !(how.opacity > 0.0f))
    return;
  Op op;
  op.kind = Op::Kind::Show;
  op.layer = layer;
  op.show = how;
  op.show.opacity = std::min(how.opacity, 1.0f);
  if (how.mask < 0 || how.mask >= made)
    op.show.how = Mask::None;
  if (op.show.how == Mask::None)
    op.show.mask = -1;
  // For some masks there is something where the layer has nothing.
  Box box = _passes[static_cast<size_t>(layer)].box;
  if (const PhVector2f &by = how.offset; by.x() != 0.0f || by.y() != 0.0f) {
    Bounds bounds;
    if (!box.empty())
      for (const PhVector2f &p :
           {PhVector2f(static_cast<float>(box.x0), static_cast<float>(box.y0)),
            PhVector2f(static_cast<float>(box.x1), static_cast<float>(box.y1))})
        bounds.add(p + by);
    box = bounds.pixels(whole());
  }
  if (op.show.how == Mask::Add || op.show.how == Mask::Difference ||
      op.show.how == Mask::Lighten)
    box = box.with(_passes[static_cast<size_t>(op.show.mask)].box);
  if (box.cut(_open.back().cuts.back().box).empty())
    return;
  if (_open.back().pass.ops.empty())
    op.show.blend = Blend::Normal;
  const float needs =
      worth(layer) + (op.show.mask >= 0 ? worth(op.show.mask) : 0.0f);
  // A pass cannot read what it draws on.
  if (!blendsInPlace(op.show.blend, _terms))
    op.under = goOn();
  else if (_open.back().held > 0.0f && _open.back().held + needs > kMostHeld &&
           !_open.back().pass.ops.empty())
    goOn();
  _open.back().held += needs;
  add(std::move(op), box);
}
