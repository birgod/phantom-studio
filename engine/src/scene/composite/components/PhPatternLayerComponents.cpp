#include "scene/composite/components/PhPatternLayerComponents.hpp"

#include "graph/PhChannels.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPanelPainter.hpp"
#include "scene/PhControlBoard.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <locale>
#include <map>
#include <numbers>
#include <optional>
#include <sstream>
#include <utility>

namespace {

using Phase = PhScenePointer::Phase;

// As near as a finger comes to what it means, in pixels.
constexpr float kNear = 14.0f;

float cornerOf(const PhVector2f &size) {
  return std::min(8.0f, std::min(size.x(), size.y()) * 0.18f);
}

PhVariant listOf(const std::vector<double> &values) {
  auto list = std::make_shared<std::vector<PhVariant>>();
  for (const double value : values)
    list->emplace_back(value);
  return PhVariant(std::move(list));
}

PhColor faded(PhColor color, float alpha) {
  color.a *= alpha;
  return color;
}

} // namespace

// ── Stretches of a line ─────────────────────────────────────────────────────

struct PhRangesLayerComponent::Impl {
  struct Range {
    double low = 0.0;
    double high = 0.0;
    bool operator==(const Range &) const = default;
  };
  std::vector<Range> ranges;
  int most = 16;
  double minimum = 0.0;
  double maximum = 1.0;
  double step = 0.0;

  // What the pointer holds: one hand works on it at a time, as each moves what
  // the other's may go to.
  enum class Grip { None, New, Low, High, Both };
  Grip grip = Grip::None;
  int pointer = -1;
  size_t held = 0;
  double from = 0.0; // the value under it as it pressed
  Range before;

  double least() const { return std::min(minimum, maximum); }
  double greatest() const { return std::max(minimum, maximum); }
  double fitted(double number) const {
    if (step > 0.0)
      number = minimum + std::round((number - minimum) / step) * step;
    return std::clamp(number, least(), greatest());
  }
  // Where the held one may go: from the end of the one before it to the
  // beginning of the one after.
  Range room(size_t index) const {
    return {index > 0 ? ranges[index - 1].high : least(),
            index + 1 < ranges.size() ? ranges[index + 1].low : greatest()};
  }
  void letGo() {
    grip = Grip::None;
    pointer = -1;
  }
};

PhRangesLayerComponent::PhRangesLayerComponent()
    : _impl(std::make_unique<Impl>()) {
  state()->setValue(listOf({}));
}
PhRangesLayerComponent::~PhRangesLayerComponent() = default;

std::vector<double> PhRangesLayerComponent::ranges() const {
  std::vector<double> all;
  for (const Impl::Range &range : _impl->ranges) {
    all.push_back(_impl->fitted(range.low));
    all.push_back(_impl->fitted(range.high));
  }
  return all;
}

void PhRangesLayerComponent::changed(const std::vector<double> &before) {
  touch();
  if (std::vector<double> now = ranges(); now != before)
    tell("ranges", listOf(now));
}

void PhRangesLayerComponent::setRanges(const std::vector<double> &given) {
  const std::vector<double> before = ranges();
  // What a link gives back as the hand moves is what is there.
  if (given == before)
    return;
  std::vector<Impl::Range> sorted;
  for (size_t i = 0; i + 1 < given.size(); i += 2)
    if (std::isfinite(given[i]) && std::isfinite(given[i + 1]))
      sorted.push_back(
          {std::min(given[i], given[i + 1]), std::max(given[i], given[i + 1])});
  std::ranges::sort(sorted, {}, &Impl::Range::low);
  std::vector<Impl::Range> apart;
  for (const Impl::Range &range : sorted)
    if (!apart.empty() && range.low < apart.back().high)
      apart.back().high = std::max(apart.back().high, range.high);
    else if (apart.size() < static_cast<size_t>(_impl->most))
      apart.push_back(range);
  _impl->ranges = std::move(apart);
  _impl->letGo();
  changed(before);
}

int PhRangesLayerComponent::most() const { return _impl->most; }
void PhRangesLayerComponent::setMost(int count) {
  count = std::clamp(count, 1, kMost);
  if (_impl->most == count)
    return;
  const std::vector<double> before = ranges();
  _impl->most = count;
  if (_impl->ranges.size() > static_cast<size_t>(count)) {
    _impl->ranges.resize(static_cast<size_t>(count));
    _impl->letGo();
  }
  changed(before);
  notifyPropertyChanged("most");
}

double PhRangesLayerComponent::minimum() const { return _impl->minimum; }
double PhRangesLayerComponent::maximum() const { return _impl->maximum; }
double PhRangesLayerComponent::step() const { return _impl->step; }

#define PH_RANGES(Set, field, accepted)                                        \
  void PhRangesLayerComponent::Set(double given) {                             \
    if (!std::isfinite(given) || _impl->field == (accepted))                   \
      return;                                                                  \
    const std::vector<double> before = ranges();                               \
    _impl->field = (accepted);                                                 \
    changed(before);                                                           \
    notifyPropertyChanged(#field);                                             \
  }

PH_RANGES(setMinimum, minimum, given)
PH_RANGES(setMaximum, maximum, given)
PH_RANGES(setStep, step, std::max(0.0, given))

#undef PH_RANGES

void PhRangesLayerComponent::pointed(const PhLayerPointer &pointer) {
  using Grip = Impl::Grip;
  using Range = Impl::Range;
  Impl &s = *_impl;
  if (pointer.phase == Phase::Scroll)
    return;
  const std::vector<double> before = ranges();
  if (pointer.phase == Phase::Release || pointer.phase == Phase::Cancel) {
    if (s.pointer != pointer.pointer)
      return;
    // One that was drawn together to nothing is gone.
    if (s.held < s.ranges.size() && s.grip != Grip::New &&
        s.fitted(s.ranges[s.held].low) == s.fitted(s.ranges[s.held].high))
      s.ranges.erase(s.ranges.begin() + static_cast<std::ptrdiff_t>(s.held));
    s.letGo();
    changed(before);
    return;
  }
  const bool standing = pointer.size.y() > pointer.size.x();
  const float length = standing ? pointer.size.y() : pointer.size.x();
  const float part = standing ? 1.0f - pointer.at.y() / pointer.size.y()
                              : pointer.at.x() / pointer.size.x();
  const double span = s.maximum - s.minimum;
  const double under =
      s.minimum + static_cast<double>(std::clamp(part, 0.0f, 1.0f)) * span;

  if (pointer.phase == Phase::Press) {
    if (s.pointer != -1)
      return;
    // The nearest there is within a finger, inside of one counting as at it.
    const double finger =
        std::abs(span) * static_cast<double>(kNear / std::max(length, 1.0f));
    size_t nearest = s.ranges.size();
    double distance = finger;
    for (size_t i = 0; i < s.ranges.size(); ++i) {
      const Range &range = s.ranges[i];
      const double off = std::max({range.low - under, under - range.high, 0.0});
      if (off < distance || (off == 0.0 && distance == 0.0)) {
        nearest = i;
        distance = off;
      }
    }
    const bool isOn = nearest < s.ranges.size();
    if (isOn && isSecondPress()) {
      s.ranges.erase(s.ranges.begin() + static_cast<std::ptrdiff_t>(nearest));
      changed(before);
      return;
    }
    s.pointer = pointer.pointer;
    s.from = under;
    if (!isOn) {
      // Made as it is drawn: a tap makes none.
      s.grip = Grip::New;
      return;
    }
    s.held = nearest;
    s.before = s.ranges[nearest];
    // An end leaves a third of what is between them for both.
    const double end = std::min(finger, (s.before.high - s.before.low) / 3.0);
    s.grip = under <= s.before.low + end    ? Grip::Low
             : under >= s.before.high - end ? Grip::High
                                            : Grip::Both;
    return;
  }
  if (s.pointer != pointer.pointer)
    return;

  if (s.grip == Grip::New) {
    if (s.fitted(under) == s.fitted(s.from) ||
        s.ranges.size() >= static_cast<size_t>(s.most))
      return;
    const auto after = std::ranges::find_if(
        s.ranges, [&](const Range &range) { return range.low > s.from; });
    s.held = static_cast<size_t>(after - s.ranges.begin());
    s.ranges.insert(after, {s.from, s.from});
    s.before = s.ranges[s.held];
    s.grip = under < s.from ? Grip::Low : Grip::High;
  }
  if (s.held >= s.ranges.size())
    return s.letGo();
  Range &range = s.ranges[s.held];
  const Range room = s.room(s.held);
  const double to = s.fitted(under);
  switch (s.grip) {
  case Grip::Low:
    range.low = std::clamp(to, room.low, range.high);
    break;
  case Grip::High:
    range.high = std::clamp(to, range.low, room.high);
    break;
  case Grip::Both: {
    double by = under - s.from;
    if (s.step > 0.0)
      by = std::round(by / s.step) * s.step;
    by = std::clamp(by, std::min(room.low - s.before.low, 0.0),
                    std::max(room.high - s.before.high, 0.0));
    range = {s.before.low + by, s.before.high + by};
    break;
  }
  default:
    break;
  }
  changed(before);
}

void PhRangesLayerComponent::onStop() {
  _impl->letGo();
  PhControlLayerComponent::onStop();
}

void PhRangesLayerComponent::paint(PhPanelPainter &painter,
                                   const PhVector2f &size) const {
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), cornerOf(size));
  const bool standing = size.y() > size.x();
  const float length = standing ? size.y() : size.x();
  const float height = letters(size) * 0.85f;
  const double span = _impl->maximum - _impl->minimum;
  const PhColor fill = mix(background(), color(), 0.75f);
  const std::vector<double> all = ranges();
  for (size_t i = 0; span != 0.0 && i + 1 < all.size(); i += 2) {
    const auto along = [&](double value) {
      const auto part = static_cast<float>((value - _impl->minimum) / span);
      return (standing ? 1.0f - part : part) * length;
    };
    const float a = along(all[i]), b = along(all[i + 1]);
    const float from = std::min(a, b), wide = std::abs(a - b);
    const auto place = [&](float at, float of) {
      return standing ? PhRectf{0.0f, at, size.x(), of}
                      : PhRectf{at, 0.0f, of, size.y()};
    };
    painter.rect(place(from, wide), fill);
    for (const float end : {from, from + wide})
      painter.rect(place(std::clamp(end - 1.0f, 0.0f, length - 2.0f), 2.0f),
                   color());
    if (wide > height * (standing ? 1.5f : 3.0f))
      painter.text(std::format("{} – {}",
                               numberText(all[i], _impl->minimum,
                                          _impl->maximum, _impl->step),
                               numberText(all[i + 1], _impl->minimum,
                                          _impl->maximum, _impl->step)),
                   standing ? PhRectf{2.0f, from, size.x() - 4.0f, wide}
                            : PhRectf{from + 3.0f, 0.0f, wide - 6.0f, size.y()},
                   height, textColor());
  }
  painter.text(label(), {8.0f, 2.0f, size.x() - 16.0f, height * 1.3f},
               height * 0.8f, mix(background(), textColor(), 0.8f),
               PhTextAlign::Left);
}

// ── Among points ────────────────────────────────────────────────────────────

struct PhBlendPadLayerComponent::Impl {
  struct Point {
    std::string name;
    PhVector2f at{0.5f, 0.5f};
    float radius = 0.5f;
  };
  PhVector2f value{0.5f, 0.5f};
  std::vector<std::string> lines;
  std::vector<Point> points;
  std::shared_ptr<const PhChannels::Names> names;
  bool shared = false;
  bool movable = false;

  int pointer = -1;
  std::optional<size_t> held; // a point; otherwise the hand itself

  // As far as it can be read: what is left out is in the middle.
  static Point read(const std::string &line) {
    Point point;
    const size_t equals = line.rfind('=');
    point.name = line.substr(0, equals);
    const size_t last = point.name.find_last_not_of(" \t");
    point.name.resize(last == std::string::npos ? 0 : last + 1);
    if (equals == std::string::npos)
      return point;
    std::string numbers = line.substr(equals + 1);
    std::ranges::replace(numbers, ',', ' ');
    std::istringstream in(numbers);
    in.imbue(std::locale::classic());
    float x = 0.0f, y = 0.0f, radius = 0.0f;
    if (in >> x)
      point.at.x() = std::clamp(x, 0.0f, 1.0f);
    if (in >> y)
      point.at.y() = std::clamp(y, 0.0f, 1.0f);
    if (in >> radius)
      point.radius = std::clamp(radius, 0.01f, 2.0f);
    return point;
  }
  static std::string written(const Point &point) {
    return std::format("{} = {:.3g}, {:.3g}, {:.3g}", point.name, point.at.x(),
                       point.at.y(), point.radius);
  }
  void readAll() {
    points.clear();
    auto made = std::make_shared<PhChannels::Names>();
    for (const std::string &line : lines) {
      points.push_back(read(line));
      made->push_back(points.back().name.empty()
                          ? std::format("{}", points.size())
                          : points.back().name);
    }
    PhChannels::makeUnique(*made);
    names = std::move(made);
  }
};

PhBlendPadLayerComponent::PhBlendPadLayerComponent()
    : _impl(std::make_unique<Impl>()) {
  _impl->lines = {"A = 0.2, 0.2, 0.6", "B = 0.8, 0.2, 0.6",
                  "C = 0.5, 0.8, 0.6"};
  _impl->readAll();
  tellWeights();
}
PhBlendPadLayerComponent::~PhBlendPadLayerComponent() = default;

std::vector<double> PhBlendPadLayerComponent::weights() const {
  std::vector<double> all;
  double total = 0.0;
  for (const Impl::Point &point : _impl->points) {
    const float away = std::hypot(_impl->value.x() - point.at.x(),
                                  _impl->value.y() - point.at.y());
    all.push_back(
        static_cast<double>(std::max(1.0f - away / point.radius, 0.0f)));
    total += all.back();
  }
  if (_impl->shared && total > 0.0)
    for (double &weight : all)
      weight /= total;
  return all;
}

void PhBlendPadLayerComponent::tellWeights() {
  tell("weights",
       PhVariant(std::make_shared<PhChannels>(_impl->names, weights())));
}

const PhVector2f &PhBlendPadLayerComponent::value() const {
  return _impl->value;
}
void PhBlendPadLayerComponent::setValue(const PhVector2f &given) {
  if (!std::isfinite(given.x()) || !std::isfinite(given.y()))
    return;
  const PhVector2f value{std::clamp(given.x(), 0.0f, 1.0f),
                         std::clamp(given.y(), 0.0f, 1.0f)};
  if (_impl->value == value)
    return;
  _impl->value = value;
  tellWeights();
  notifyPropertyChanged("value");
}

const std::vector<std::string> &PhBlendPadLayerComponent::points() const {
  return _impl->lines;
}
void PhBlendPadLayerComponent::setPoints(
    const std::vector<std::string> &lines) {
  if (_impl->lines == lines)
    return;
  _impl->lines = lines;
  if (_impl->lines.size() > static_cast<size_t>(kMost))
    _impl->lines.resize(static_cast<size_t>(kMost));
  _impl->readAll();
  if (_impl->held && *_impl->held >= _impl->points.size()) {
    _impl->held.reset();
    _impl->pointer = -1;
  }
  tellWeights();
  notifyPropertyChanged("points");
}

bool PhBlendPadLayerComponent::shared() const { return _impl->shared; }
void PhBlendPadLayerComponent::setShared(bool shared) {
  if (_impl->shared == shared)
    return;
  _impl->shared = shared;
  tellWeights();
  notifyPropertyChanged("shared");
}

bool PhBlendPadLayerComponent::movable() const { return _impl->movable; }
void PhBlendPadLayerComponent::setMovable(bool movable) {
  if (_impl->movable == movable)
    return;
  _impl->movable = movable;
  notifyPropertyChanged("movable");
}

void PhBlendPadLayerComponent::pointed(const PhLayerPointer &pointer) {
  Impl &s = *_impl;
  if (pointer.phase == Phase::Release || pointer.phase == Phase::Cancel) {
    if (s.pointer == pointer.pointer) {
      s.pointer = -1;
      s.held.reset();
    }
    return;
  }
  if (pointer.phase == Phase::Press) {
    if (s.pointer != -1)
      return;
    s.pointer = pointer.pointer;
    s.held.reset();
    float nearest = kNear;
    for (size_t i = 0; s.movable && i < s.points.size(); ++i) {
      const float away = std::hypot(
          s.points[i].at.x() * pointer.size.x() - pointer.at.x(),
          (1.0f - s.points[i].at.y()) * pointer.size.y() - pointer.at.y());
      if (away < nearest) {
        nearest = away;
        s.held = i;
      }
    }
    if (s.held)
      return;
  }
  if (s.pointer != pointer.pointer || pointer.phase == Phase::Scroll)
    return;
  const PhVector2f at{
      std::clamp(pointer.at.x() / pointer.size.x(), 0.0f, 1.0f),
      std::clamp(1.0f - pointer.at.y() / pointer.size.y(), 0.0f, 1.0f)};
  if (!s.held)
    return setValue(at);
  Impl::Point point = s.points[*s.held];
  point.at = at;
  std::vector<std::string> lines = s.lines;
  lines[*s.held] = Impl::written(point);
  setPoints(lines);
}

void PhBlendPadLayerComponent::onStop() {
  _impl->pointer = -1;
  _impl->held.reset();
  PhControlLayerComponent::onStop();
}

void PhBlendPadLayerComponent::paint(PhPanelPainter &painter,
                                     const PhVector2f &size) const {
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), cornerOf(size));
  painter.clipTo({0.0f, 0.0f, size.x(), size.y()});
  const std::vector<double> near = weights();
  const float height =
      textSize() > 0.0f
          ? textSize()
          : std::clamp(std::min(size.x(), size.y()) * 0.07f, 9.0f, 20.0f);
  constexpr int kSides = 48;
  for (size_t i = 0; i < near.size(); ++i) {
    const Impl::Point &point = _impl->points[i];
    const PhVector2f center{point.at.x() * size.x(),
                            (1.0f - point.at.y()) * size.y()};
    std::vector<PhVector2f> around;
    for (int side = 0; side < kSides; ++side) {
      const float turn =
          2.0f * std::numbers::pi_v<float> * static_cast<float>(side) / kSides;
      around.push_back({center.x() + std::cos(turn) * point.radius * size.x(),
                        center.y() + std::sin(turn) * point.radius * size.y()});
    }
    painter.area(around,
                 faded(color(), 0.10f + 0.45f * static_cast<float>(near[i])));
    around.push_back(around.front());
    painter.line(std::move(around), 1.5f, faded(color(), 0.6f));
  }
  // Over every circle, or the last would hide the names of the first.
  for (size_t i = 0; i < near.size(); ++i) {
    const Impl::Point &point = _impl->points[i];
    const PhVector2f center{point.at.x() * size.x(),
                            (1.0f - point.at.y()) * size.y()};
    painter.disc(center, 3.0f, textColor());
    painter.text(std::format("{} {:.2f}", point.name, near[i]),
                 {center.x() - size.x() * 0.25f, center.y() + 4.0f,
                  size.x() * 0.5f, height * 1.4f},
                 height, textColor());
  }
  const float dot =
      std::clamp(std::min(size.x(), size.y()) * 0.035f, 5.0f, 12.0f);
  const PhVector2f hand{_impl->value.x() * size.x(),
                        (1.0f - _impl->value.y()) * size.y()};
  painter.disc(hand, dot + 2.0f, background());
  painter.disc(hand, dot, textColor());
  painter.text(label(), {8.0f, 4.0f, size.x() - 16.0f, height * 1.5f}, height,
               textColor(), PhTextAlign::Left);
  painter.clipNoMore();
}

// ── Rows and columns ────────────────────────────────────────────────────────

struct PhMatrixLayerComponent::Impl {
  int columns = 8;
  int rows = 4;
  std::vector<double> cells = std::vector<double>(32, 0.0);
  bool levels = false;
  bool onePerRow = false;
  bool onePerColumn = false;
  std::vector<std::string> rowNames;
  std::vector<std::string> columnNames;

  struct Stroke {
    PhVector2f at{0.0f, 0.0f};
    double level = 0.0; // what it leaves behind, or began at
    int column = 0;
    int row = 0;
  };
  std::map<int, Stroke> strokes;

  double &at(int column, int row) {
    return cells[static_cast<size_t>(row) * static_cast<size_t>(columns) +
                 static_cast<size_t>(column)];
  }
  void resize(int newColumns, int newRows) {
    std::vector<double> kept(
        static_cast<size_t>(newColumns) * static_cast<size_t>(newRows), 0.0);
    for (int row = 0; row < std::min(rows, newRows); ++row)
      for (int column = 0; column < std::min(columns, newColumns); ++column)
        kept[static_cast<size_t>(row) * static_cast<size_t>(newColumns) +
             static_cast<size_t>(column)] = at(column, row);
    cells = std::move(kept);
    columns = newColumns;
    rows = newRows;
    strokes.clear();
  }

  // Where the cells are: what names take is beside them.
  PhRectf area(const PhVector2f &size) const {
    const float left = rowNames.empty() ? 0.0f : size.x() * 0.2f;
    const float top =
        columnNames.empty() ? 0.0f : std::min(size.y() * 0.2f, 28.0f);
    return {left, top, size.x() - left, size.y() - top};
  }
  std::pair<int, int> cellAt(const PhVector2f &at,
                             const PhVector2f &size) const {
    const PhRectf cells = area(size);
    const auto place = [](float along, float length, int count) {
      return std::clamp(static_cast<int>(std::floor(along / length *
                                                    static_cast<float>(count))),
                        0, count - 1);
    };
    return {place(at.x() - cells.x(), cells.width(), columns),
            place(at.y() - cells.y(), cells.height(), rows)};
  }
  static double fitted(double level) {
    return std::isfinite(level) ? std::clamp(level, 0.0, 1.0) : 0.0;
  }
};

PhMatrixLayerComponent::PhMatrixLayerComponent()
    : _impl(std::make_unique<Impl>()) {
  state()->setValue(listOf(_impl->cells));
}
PhMatrixLayerComponent::~PhMatrixLayerComponent() = default;

int PhMatrixLayerComponent::columns() const { return _impl->columns; }
void PhMatrixLayerComponent::setColumns(int columns) {
  columns = std::clamp(columns, 1, kMost);
  if (_impl->columns == columns)
    return;
  _impl->resize(columns, _impl->rows);
  tell("cells", listOf(cells()));
  notifyPropertyChanged("columns");
}
int PhMatrixLayerComponent::rows() const { return _impl->rows; }
void PhMatrixLayerComponent::setRows(int rows) {
  rows = std::clamp(rows, 1, kMost);
  if (_impl->rows == rows)
    return;
  _impl->resize(_impl->columns, rows);
  tell("cells", listOf(cells()));
  notifyPropertyChanged("rows");
}

std::vector<double> PhMatrixLayerComponent::cells() const {
  return _impl->cells;
}
void PhMatrixLayerComponent::setCells(const std::vector<double> &given) {
  std::vector<double> kept = given;
  kept.resize(_impl->cells.size(), 0.0);
  std::ranges::transform(kept, kept.begin(), Impl::fitted);
  if (_impl->cells == kept)
    return;
  _impl->cells = std::move(kept);
  tell("cells", listOf(cells()));
}

bool PhMatrixLayerComponent::levels() const { return _impl->levels; }
bool PhMatrixLayerComponent::onePerRow() const { return _impl->onePerRow; }
bool PhMatrixLayerComponent::onePerColumn() const {
  return _impl->onePerColumn;
}
const std::vector<std::string> &PhMatrixLayerComponent::rowNames() const {
  return _impl->rowNames;
}
const std::vector<std::string> &PhMatrixLayerComponent::columnNames() const {
  return _impl->columnNames;
}

#define PH_MATRIX(Set, Type, field)                                            \
  void PhMatrixLayerComponent::Set(Type given) {                               \
    if (_impl->field == given)                                                 \
      return;                                                                  \
    _impl->field = given;                                                      \
    touch();                                                                   \
    notifyPropertyChanged(#field);                                             \
  }

PH_MATRIX(setLevels, bool, levels)
PH_MATRIX(setOnePerRow, bool, onePerRow)
PH_MATRIX(setOnePerColumn, bool, onePerColumn)
PH_MATRIX(setRowNames, const std::vector<std::string> &, rowNames)
PH_MATRIX(setColumnNames, const std::vector<std::string> &, columnNames)

#undef PH_MATRIX

void PhMatrixLayerComponent::put(int column, int row, double level) {
  std::vector<double> cells = _impl->cells;
  const auto cell = [&](int c, int r) -> double & {
    return cells[static_cast<size_t>(r) * static_cast<size_t>(_impl->columns) +
                 static_cast<size_t>(c)];
  };
  if (level > 0.0) {
    for (int c = 0; _impl->onePerRow && c < _impl->columns; ++c)
      cell(c, row) = 0.0;
    for (int r = 0; _impl->onePerColumn && r < _impl->rows; ++r)
      cell(column, r) = 0.0;
  }
  cell(column, row) = level;
  setCells(cells);
}

void PhMatrixLayerComponent::pointed(const PhLayerPointer &pointer) {
  if (pointer.phase == Phase::Release || pointer.phase == Phase::Cancel) {
    _impl->strokes.erase(pointer.pointer);
    return;
  }
  const auto [column, row] = _impl->cellAt(pointer.at, pointer.size);
  if (pointer.phase == Phase::Press) {
    const PhRectf area = _impl->area(pointer.size);
    if (pointer.at.x() < area.x() || pointer.at.y() < area.y())
      return; // a name
    const double now = _impl->at(column, row);
    const bool switches = !_impl->levels || isSecondPress();
    const double level = !switches ? now : now > 0.0 ? 0.0 : 1.0;
    _impl->strokes[pointer.pointer] = {pointer.at, level, column, row};
    if (switches)
      put(column, row, level);
    return;
  }
  const auto found = _impl->strokes.find(pointer.pointer);
  if (found == _impl->strokes.end() || pointer.phase != Phase::Move)
    return;
  Impl::Stroke &stroke = found->second;
  if (_impl->levels) {
    // The whole way is as high as the cell, and no less than a hand can do.
    const float way = std::max(_impl->area(pointer.size).height() /
                                   static_cast<float>(_impl->rows),
                               100.0f);
    put(stroke.column, stroke.row,
        Impl::fitted(
            stroke.level +
            static_cast<double>((stroke.at.y() - pointer.at.y()) / way)));
    return;
  }
  // Every cell on the way there, as a fast stroke passes over some.
  const Impl::Stroke from = stroke;
  stroke.at = pointer.at;
  stroke.column = column;
  stroke.row = row;
  const int steps =
      std::max(std::abs(column - from.column), std::abs(row - from.row));
  for (int i = 1; i <= steps; ++i) {
    const float part = static_cast<float>(i) / static_cast<float>(steps);
    put(static_cast<int>(
            std::lround(std::lerp(static_cast<float>(from.column),
                                  static_cast<float>(column), part))),
        static_cast<int>(std::lround(std::lerp(static_cast<float>(from.row),
                                               static_cast<float>(row), part))),
        from.level);
  }
}

void PhMatrixLayerComponent::onStop() {
  _impl->strokes.clear();
  PhControlLayerComponent::onStop();
}

void PhMatrixLayerComponent::paint(PhPanelPainter &painter,
                                   const PhVector2f &size) const {
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), cornerOf(size));
  const PhRectf area = _impl->area(size);
  const float wide = area.width() / static_cast<float>(_impl->columns);
  const float high = area.height() / static_cast<float>(_impl->rows);
  const float gap = std::min(std::min(wide, high) * 0.12f, 4.0f);
  const PhColor off = mix(background(), textColor(), 0.10f);
  const float round = std::min(wide, high) * 0.12f;
  for (int row = 0; row < _impl->rows; ++row)
    for (int column = 0; column < _impl->columns; ++column) {
      const PhRectf cell{area.x() + static_cast<float>(column) * wide + gap,
                         area.y() + static_cast<float>(row) * high + gap,
                         wide - 2.0f * gap, high - 2.0f * gap};
      painter.rect(cell, off, round);
      const auto level = static_cast<float>(_impl->at(column, row));
      if (level > 0.0f)
        painter.rect({cell.x(), cell.y() + cell.height() * (1.0f - level),
                      cell.width(), cell.height() * level},
                     color(), std::min(round, cell.height() * level * 0.5f));
    }
  const float height =
      textSize() > 0.0f ? textSize() : std::clamp(high * 0.4f, 8.0f, 16.0f);
  const auto rowCount =
      std::min(_impl->rowNames.size(), static_cast<size_t>(_impl->rows));
  for (size_t i = 0; i < rowCount; ++i)
    painter.text(
        _impl->rowNames[i],
        {4.0f, area.y() + static_cast<float>(i) * high, area.x() - 8.0f, high},
        height, textColor(), PhTextAlign::Right);
  const auto columnCount =
      std::min(_impl->columnNames.size(), static_cast<size_t>(_impl->columns));
  for (size_t i = 0; i < columnCount; ++i)
    painter.text(_impl->columnNames[i],
                 {area.x() + static_cast<float>(i) * wide + 1.0f, 0.0f,
                  wide - 2.0f, area.y()},
                 height, textColor());
}

PH_REGISTRATION {
  PhType<PhRangesLayerComponent>("RangesLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Ranges")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .typeMeta(PhMeta::Description,
                "Several stretches of one line that never lie over each other. "
                "Drag where there is none to make one, drag an end or all of "
                "it to move it, and double-click it to take it away.")
      .property("most", &PhRangesLayerComponent::most,
                &PhRangesLayerComponent::setMost)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhRangesLayerComponent::kMost)
      .meta(PhMeta::Description, "How many there may be.")
      .property("minimum", &PhRangesLayerComponent::minimum,
                &PhRangesLayerComponent::setMinimum)
      .meta(PhMeta::Description, "The value at the left, or at the bottom.")
      .property("maximum", &PhRangesLayerComponent::maximum,
                &PhRangesLayerComponent::setMaximum)
      .property("step", &PhRangesLayerComponent::step,
                &PhRangesLayerComponent::setStep)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "Only every so much; 0 is any value.")
      .property("ranges", &PhRangesLayerComponent::ranges,
                &PhRangesLayerComponent::setRanges)
      .meta(PhMeta::Description,
            "From where to where each is: two numbers for each, the lowest "
            "first.");

  PhType<PhBlendPadLayerComponent>("BlendPadLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Blend Pad")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .typeMeta(PhMeta::Description,
                "Points with a circle each, and how near the hand is to every "
                "one of them: to go between several looks or sounds at once. A "
                "Control node gives that as channels named after the points.")
      .property("points", &PhBlendPadLayerComponent::points,
                &PhBlendPadLayerComponent::setPoints)
      .meta(PhMeta::Description,
            "One a line, as \"Warm = 0.2, 0.8, 0.5\": its name, how far across "
            "and up it is, 0 to 1, and how large its circle is.")
      .property("shared", &PhBlendPadLayerComponent::shared,
                &PhBlendPadLayerComponent::setShared)
      .meta(PhMeta::Description,
            "They come to 1 together, wherever one of them is reached.")
      .property("movable", &PhBlendPadLayerComponent::movable,
                &PhBlendPadLayerComponent::setMovable)
      .meta(PhMeta::Description,
            "A point that is dragged moves. Otherwise the hand goes there.")
      .property("value", &PhBlendPadLayerComponent::value,
                &PhBlendPadLayerComponent::setValue)
      .meta(PhMeta::Description, "Where the hand is, 0 to 1 across and up.")
      .readOnlyProperty("weights", &PhBlendPadLayerComponent::weights)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "How near it is to each: 1 at its point, 0 at the edge of its "
            "circle.");

  PhType<PhMatrixLayerComponent>("MatrixLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Matrix")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .typeMeta(PhMeta::Description,
                "Rows and columns of cells to switch: which input goes to "
                "which output, which step plays which sound. A stroke switches "
                "all it goes over the same way.")
      .property("columns", &PhMatrixLayerComponent::columns,
                &PhMatrixLayerComponent::setColumns)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhMatrixLayerComponent::kMost)
      .property("rows", &PhMatrixLayerComponent::rows,
                &PhMatrixLayerComponent::setRows)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhMatrixLayerComponent::kMost)
      .property("cells", &PhMatrixLayerComponent::cells,
                &PhMatrixLayerComponent::setCells)
      .meta(PhMeta::Description,
            "Row by row from the top, 0 is off and 1 on. The List node's Group "
            "makes a list for each row of it.")
      .property("levels", &PhMatrixLayerComponent::levels,
                &PhMatrixLayerComponent::setLevels)
      .meta(PhMeta::Description,
            "How much, and not only whether: drag a cell up or down, or "
            "double-click it for all or nothing.")
      .property("onePerRow", &PhMatrixLayerComponent::onePerRow,
                &PhMatrixLayerComponent::setOnePerRow)
      .meta(PhMeta::Description,
            "One that is switched on switches the others of its row off.")
      .property("onePerColumn", &PhMatrixLayerComponent::onePerColumn,
                &PhMatrixLayerComponent::setOnePerColumn)
      .meta(PhMeta::Description, "The same for its column.")
      .property("rowNames", &PhMatrixLayerComponent::rowNames,
                &PhMatrixLayerComponent::setRowNames)
      .meta(PhMeta::Description, "What is written beside the rows.")
      .property("columnNames", &PhMatrixLayerComponent::columnNames,
                &PhMatrixLayerComponent::setColumnNames)
      .meta(PhMeta::Description, "What is written over the columns.");
}
