#include "graph/nodes/drawing/PhDrawingNodes.hpp"

#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhListValue.hpp"
#include "graph/PhNumericValue.hpp"
#include "math/PhPolyline.hpp"
#include "ml/PhTensor.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhDrawing.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <optional>
#include <utility>
#include <vector>

namespace {

// Of one node: more than this is a table read by mistake.
constexpr size_t kMostMarks = 100000;

// The numbers of a pin. Nothing for one that has no value, or no numbers.
std::optional<std::vector<double>>
numbersOf(const PhGraphNode &node, const char *pin, std::string &problem) {
  const PhVariant &value = node.findInput(pin)->value();
  if (!value.isValid() || value.isNull())
    return std::nullopt;
  if (value.isBool())
    return std::vector<double>{value.toBool() ? 1.0 : 0.0};
  auto numbers = PhNumericValue::from(value);
  if (!numbers) {
    // An empty list is a list.
    if (phIsStructured(value) && phItemsOf(value).empty())
      return std::vector<double>{};
    if (problem.empty())
      problem = std::format("{} is no numbers.", pin);
    return std::nullopt;
  }
  return std::move(numbers->numbers);
}

// The places of a node: what is at `points`, x and y for each -- or x, y and z
// of a vector or a tensor of those -- and `x` and `y` added to that.
std::optional<std::vector<PhVector2f>> placesOf(const PhGraphNode &node,
                                                std::string &problem) {
  std::vector<PhVector2f> places;
  bool any = false;
  const PhVariant &points = node.findInput("points")->value();
  if (points.isValid() && !points.isNull()) {
    any = true;
    if (const auto numbers = PhNumericValue::from(points)) {
      size_t width = 2;
      if (numbers->kind == PhNumericValue::Kind::Tensor &&
          numbers->shape.size() > 1)
        width =
            static_cast<size_t>(std::max<int64_t>(numbers->shape.back(), 0));
      else if (numbers->kind == PhNumericValue::Kind::Vector &&
               numbers->count() == 3)
        width = 3;
      if (width < 2 || width > 4 || numbers->count() % width != 0) {
        problem = "points takes x and y for each place.";
        return std::nullopt;
      }
      for (size_t i = 0; i < numbers->count(); i += width)
        places.emplace_back(static_cast<float>(numbers->numbers[i]),
                            static_cast<float>(numbers->numbers[i + 1]));
    } else {
      // A list of vectors.
      for (const PhVariant &item : phItemsOf(points)) {
        const auto one = PhNumericValue::from(item);
        if (!one || one->count() < 2) {
          problem = "points takes x and y for each place.";
          return std::nullopt;
        }
        places.emplace_back(static_cast<float>(one->numbers[0]),
                            static_cast<float>(one->numbers[1]));
      }
    }
  }
  const auto x = numbersOf(node, "x", problem);
  const auto y = numbersOf(node, "y", problem);
  if (!x && !y)
    return any ? std::optional(std::move(places)) : std::nullopt;
  const size_t count =
      std::max({places.size(), x ? x->size() : 0, y ? y->size() : 0});
  if ((x && x->empty()) || (y && y->empty()) || (any && places.empty()))
    return std::vector<PhVector2f>{};
  std::vector<PhVector2f> sums(count);
  for (size_t i = 0; i < count; ++i) {
    const PhVector2f at =
        places.empty() ? PhVector2f{0.0f, 0.0f} : places[i % places.size()];
    sums[i] = {at.x() + (x ? static_cast<float>((*x)[i % x->size()]) : 0.0f),
               at.y() + (y ? static_cast<float>((*y)[i % y->size()]) : 0.0f)};
  }
  return sums;
}

// One for each mark: a colour, a list of them, or a tensor of red, green, blue
// and alpha. A row of single numbers is a brightness each.
std::vector<PhColor> colorsOf(const PhGraphNode &node, const PhColor &without,
                              std::string &problem) {
  const PhVariant &value = node.findInput("colors")->value();
  std::vector<PhColor> colors;
  if (!value.isValid() || value.isNull())
    return {without};
  const auto add = [&](const PhNumericValue &numbers, size_t width) {
    for (size_t i = 0; i + width <= numbers.count(); i += width) {
      const auto part = [&](size_t k) {
        return static_cast<float>(numbers.numbers[i + (width < 3 ? 0 : k)]);
      };
      colors.emplace_back(part(0), part(1), part(2),
                          width == 4 ? part(3) : without.a);
    }
  };
  if (const auto numbers = PhNumericValue::from(value)) {
    size_t width = 1;
    if (numbers->kind == PhNumericValue::Kind::Color ||
        (numbers->kind == PhNumericValue::Kind::Vector &&
         numbers->count() >= 3))
      width = numbers->count();
    else if (numbers->kind == PhNumericValue::Kind::Tensor &&
             numbers->shape.size() > 1)
      width = static_cast<size_t>(std::max<int64_t>(numbers->shape.back(), 1));
    if (width == 1 || width == 3 || width == 4)
      add(*numbers, width);
    else if (problem.empty())
      problem = "colors takes red, green, blue and alpha for each.";
  } else {
    for (const PhVariant &item : phItemsOf(value))
      if (const auto one = PhNumericValue::from(item);
          one && (one->count() == 1 || one->count() == 3 || one->count() == 4))
        add(*one, one->count());
      else if (problem.empty())
        problem = "colors takes red, green, blue and alpha for each.";
  }
  if (colors.empty())
    colors.push_back(without);
  return colors;
}

// Which places each line goes through, the lines as they first come, and the
// number of each. All are of one line without numbers, or with only one.
struct Lines {
  std::vector<std::vector<size_t>> places;
  std::vector<double> numbers;
};
std::optional<Lines> linesOf(size_t count,
                             const std::optional<std::vector<double>> &numbers,
                             std::string &problem) {
  Lines lines;
  if (!numbers || numbers->size() == 1) {
    lines.places.emplace_back(count);
    std::iota(lines.places.front().begin(), lines.places.front().end(),
              size_t{0});
    lines.numbers.push_back(numbers ? numbers->front() : 0.0);
    return lines;
  }
  if (numbers->size() != count) {
    problem = std::format("line has {} numbers for {} places: it takes one for "
                          "each.",
                          numbers->size(), count);
    return std::nullopt;
  }
  std::map<double, size_t> known;
  for (size_t i = 0; i < count; ++i) {
    const double number = (*numbers)[i];
    if (std::isnan(number))
      continue; // it is of none
    const auto [line, isNew] = known.try_emplace(number, lines.places.size());
    if (isNew) {
      lines.places.emplace_back();
      lines.numbers.push_back(number);
    }
    lines.places[line->second].push_back(i);
  }
  return lines;
}

float at(const std::optional<std::vector<double>> &numbers, size_t i,
         float without) {
  return numbers && !numbers->empty()
             ? static_cast<float>((*numbers)[i % numbers->size()])
             : without;
}

std::string tooMany(size_t count) {
  return std::format("{} are too many: {} are drawn.", count, kMostMarks);
}

} // namespace

// --- Any of them -------------------------------------------------------------

PhDrawingNode::PhDrawingNode() {
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("under", "drawing");
  addOutput("drawing", "drawing");
}
PhDrawingNode::~PhDrawingNode() = default;

template <typename T>
void PhDrawingNode::change(T &field, const T &value, const char *name) {
  if (field == value)
    return;
  field = value;
  notifyPropertyChanged(name);
}

void PhDrawingNode::setColor(const PhColor &color) {
  change(_color, color, "color");
}

void PhDrawingNode::process() {
  auto drawing = std::make_shared<PhDrawing>();
  if (const auto under = findInput("under")->value().getAs<PhDrawing>())
    drawing->add(*under);
  if (const std::string problem = draw(*drawing); problem.empty())
    _status.ok(std::format("{} drawn.", drawing->count()));
  else
    _status.warning(problem);
  drawing->parts(); // from here on it is read from any thread
  findOutput("drawing")->setValue(PhVariant(std::move(drawing)));
}

// --- Draw Shapes -------------------------------------------------------------

PhDrawShapesNode::PhDrawShapesNode() {
  setName("Draw Shapes");
  for (const char *pin :
       {"points", "x", "y", "width", "height", "turn", "from", "to", "colors"})
    addInput(pin, "channels");
}
PhDrawShapesNode::~PhDrawShapesNode() = default;

void PhDrawShapesNode::setShape(PhDrawnShape shape) {
  change(_shape, shape, "shape");
}
void PhDrawShapesNode::setSides(int sides) {
  change(_sides, std::clamp(sides, 3, 100), "sides");
}
void PhDrawShapesNode::setSize(const PhVector2f &size) {
  change(_size, size, "size");
}
void PhDrawShapesNode::setLineWidth(float width) {
  change(_lineWidth, std::max(0.0f, width), "lineWidth");
}
void PhDrawShapesNode::setCorner(float radius) {
  change(_corner, std::max(0.0f, radius), "corner");
}

std::string PhDrawShapesNode::draw(PhDrawing &drawing) {
  std::string problem;
  // With no places it is one, at 0, 0.
  const auto places =
      placesOf(*this, problem).value_or(std::vector<PhVector2f>(1, {0, 0}));
  const auto width = numbersOf(*this, "width", problem);
  const auto height = numbersOf(*this, "height", problem);
  const auto turn = numbersOf(*this, "turn", problem);
  const auto from = numbersOf(*this, "from", problem);
  const auto to = numbersOf(*this, "to", problem);
  const std::vector<PhColor> colors = colorsOf(*this, color(), problem);
  if (places.size() > kMostMarks && problem.empty())
    problem = tooMany(places.size());

  std::vector<PhVector2f> corners; // of one 2 across, upright
  if (_shape == PhDrawnShape::Polygon || _shape == PhDrawnShape::Star) {
    const bool star = _shape == PhDrawnShape::Star;
    const int count = star ? _sides * 2 : _sides;
    for (int i = 0; i < count; ++i) {
      const float angle =
          (2.0f * static_cast<float>(i) / static_cast<float>(count) - 0.5f) *
          std::numbers::pi_v<float>;
      const float reach = star && i % 2 == 1 ? 0.45f : 1.0f;
      corners.emplace_back(std::cos(angle) * reach, std::sin(angle) * reach);
    }
  }
  for (size_t i = 0; i < std::min(places.size(), kMostMarks); ++i) {
    // With a width alone it is as high as it is wide.
    const float w = at(width, i, _size.x());
    const PhVector2f size{w, at(height, i, width ? w : _size.y())};
    const float turned = at(turn, i, 0.0f);
    const PhColor &color = colors[i % colors.size()];
    switch (_shape) {
    case PhDrawnShape::Circle:
      drawing.ellipse(places[i], size, color, _lineWidth, turned,
                      at(from, i, 0.0f), at(to, i, 360.0f));
      break;
    case PhDrawnShape::Rectangle:
      drawing.rect(places[i], size, color, _corner, _lineWidth, turned);
      break;
    case PhDrawnShape::Polygon:
    case PhDrawnShape::Star: {
      std::vector<PhVector2f> points;
      const float angle = turned * std::numbers::pi_v<float> / 180.0f;
      const float c = std::cos(angle), s = std::sin(angle);
      for (const PhVector2f &corner : corners) {
        const float x = corner.x() * size.x() * 0.5f;
        const float y = corner.y() * size.y() * 0.5f;
        points.emplace_back(places[i].x() + x * c - y * s,
                            places[i].y() + x * s + y * c);
      }
      if (_lineWidth > 0.0f)
        drawing.line(points, _lineWidth, color, true);
      else
        drawing.shape(std::move(points), color);
      break;
    }
    }
  }
  return problem;
}

// --- Draw Line ---------------------------------------------------------------

PhDrawLineNode::PhDrawLineNode() {
  setName("Draw Line");
  for (const char *pin : {"points", "x", "y", "line", "colors", "widths",
                          "from", "to", "dashOffset"})
    addInput(pin, "channels");
}
PhDrawLineNode::~PhDrawLineNode() = default;

void PhDrawLineNode::setLineWidth(float width) {
  change(_lineWidth, std::max(0.0f, width), "lineWidth");
}
void PhDrawLineNode::setClosed(bool closed) {
  change(_closed, closed, "closed");
}
void PhDrawLineNode::setFilled(bool filled) {
  change(_filled, filled, "filled");
}
void PhDrawLineNode::setSmooth(bool smooth) {
  change(_smooth, smooth, "smooth");
}
void PhDrawLineNode::setDash(float length) {
  change(_dash, std::max(0.0f, length), "dash");
}
void PhDrawLineNode::setGap(float length) {
  change(_gap, std::max(0.0f, length), "gap");
}

std::string PhDrawLineNode::draw(PhDrawing &drawing) {
  std::string problem;
  auto places = placesOf(*this, problem);
  if (!places)
    return problem.empty() ? "Connect the places the line goes through."
                           : problem;
  const auto numbers = numbersOf(*this, "line", problem);
  const auto widths = numbersOf(*this, "widths", problem);
  const auto from = numbersOf(*this, "from", problem);
  const auto to = numbersOf(*this, "to", problem);
  const auto offset = numbersOf(*this, "dashOffset", problem);
  const std::vector<PhColor> colors = colorsOf(*this, color(), problem);

  auto grouped = linesOf(places->size(), numbers, problem);
  if (!grouped)
    return problem;
  std::vector<std::vector<size_t>> &lines = grouped->places;
  if (lines.size() > kMostMarks) {
    if (problem.empty())
      problem = tooMany(lines.size());
    lines.resize(kMostMarks);
  }

  const bool colorEach = colors.size() > 1 && colors.size() == places->size();
  const bool widthEach =
      widths && widths->size() > 1 && widths->size() == places->size();
  for (size_t i = 0; i < lines.size(); ++i) {
    PhDrawing::Pen pen;
    pen.width = at(widths, i, _lineWidth);
    pen.closed = _closed;
    pen.smooth = _smooth;
    pen.dash = _dash;
    pen.gap = _gap;
    pen.dashOffset = at(offset, i, 0.0f);
    pen.from = at(from, i, 0.0f);
    pen.to = at(to, i, 1.0f);
    std::vector<PhVector2f> points;
    points.reserve(lines[i].size());
    for (const size_t place : lines[i]) {
      points.push_back((*places)[place]);
      if (colorEach)
        pen.colors.push_back(colors[place]);
      if (widthEach)
        pen.widths.push_back(static_cast<float>((*widths)[place]));
    }
    const PhColor &own = colorEach && !pen.colors.empty()
                             ? pen.colors.front()
                             : colors[i % colors.size()];
    if (!_filled)
      drawing.line(points, own, pen);
    else if (_smooth)
      drawing.shape(PhDrawing::smoothed(points, true), own);
    else
      drawing.shape(std::move(points), own);
  }
  return problem;
}

// --- Draw Plot ---------------------------------------------------------------

PhDrawPlotNode::PhDrawPlotNode() {
  setName("Draw Plot");
  addInput("values", "channels");
}
PhDrawPlotNode::~PhDrawPlotNode() = default;

void PhDrawPlotNode::setStyle(PhPlotStyle style) {
  change(_style, style, "style");
}
void PhDrawPlotNode::setPosition(const PhVector2f &position) {
  change(_position, position, "position");
}
void PhDrawPlotNode::setSize(const PhVector2f &size) {
  change(_size, size, "size");
}
void PhDrawPlotNode::setMinimum(double minimum) {
  if (std::isfinite(minimum))
    change(_minimum, minimum, "minimum");
}
void PhDrawPlotNode::setMaximum(double maximum) {
  if (std::isfinite(maximum))
    change(_maximum, maximum, "maximum");
}
void PhDrawPlotNode::setAutoRange(bool automatic) {
  change(_autoRange, automatic, "autoRange");
}
void PhDrawPlotNode::setLineWidth(float width) {
  change(_lineWidth, std::max(0.0f, width), "lineWidth");
}

std::string PhDrawPlotNode::draw(PhDrawing &drawing) {
  std::string problem;
  const auto given = numbersOf(*this, "values", problem);
  if (!given)
    return problem.empty() ? "Connect the numbers to plot." : problem;
  const std::vector<double> &values = *given;
  if (values.empty())
    return problem;

  double low = _minimum, high = _maximum;
  if (_autoRange) {
    low = std::numeric_limits<double>::infinity();
    high = -low;
    for (const double value : values)
      if (std::isfinite(value)) {
        low = std::min(low, value);
        high = std::max(high, value);
      }
    if (low > high)
      return problem; // none of them is a number
  }
  // All the same: in the middle.
  if (low == high) {
    low -= 0.5;
    high += 0.5;
  }
  const auto heightOf = [&](double value) {
    const double part = std::clamp((value - low) / (high - low), 0.0, 1.0);
    return _position.y() + _size.y() * static_cast<float>(1.0 - part);
  };
  // Of as many as there is room for: of each stretch the least and the most,
  // in the order they come in.
  struct Sample {
    float x;
    double value;
  };
  const size_t columns =
      static_cast<size_t>(std::clamp(std::abs(_size.x()), 256.0f, 4096.0f));
  const bool strips = _style == PhPlotStyle::Bars;
  const bool reduced = values.size() > columns * 2;
  std::vector<Sample> samples;
  const auto across = [&](size_t i) {
    if (strips || values.size() == 1)
      return _position.x() + _size.x() * (static_cast<float>(i) + 0.5f) /
                                 static_cast<float>(values.size());
    return _position.x() + _size.x() * static_cast<float>(i) /
                               static_cast<float>(values.size() - 1);
  };
  if (!reduced) {
    for (size_t i = 0; i < values.size(); ++i)
      samples.push_back({across(i), values[i]});
  } else {
    for (size_t column = 0; column < columns; ++column) {
      const size_t from = values.size() * column / columns;
      const size_t to = values.size() * (column + 1) / columns;
      size_t least = to, most = to;
      for (size_t i = from; i < to; ++i) {
        if (!std::isfinite(values[i]))
          continue;
        if (least == to || values[i] < values[least])
          least = i;
        if (most == to || values[i] > values[most])
          most = i;
      }
      if (least == to) {
        samples.push_back({across(from), values[from]}); // a gap
        continue;
      }
      if (strips) {
        const size_t farther =
            std::abs(values[most]) >= std::abs(values[least]) ? most : least;
        samples.push_back({across(farther), values[farther]});
        continue;
      }
      samples.push_back(
          {across(std::min(least, most)), values[std::min(least, most)]});
      if (least != most)
        samples.push_back(
            {across(std::max(least, most)), values[std::max(least, most)]});
    }
  }

  // Where 0 is, as far as it is in the box.
  const float ground = heightOf(0.0);
  switch (_style) {
  case PhPlotStyle::Line: {
    std::vector<PhVector2f> points;
    for (const Sample &sample : samples)
      points.emplace_back(sample.x,
                          std::isfinite(sample.value)
                              ? heightOf(sample.value)
                              : std::numeric_limits<float>::quiet_NaN());
    drawing.line(points, _lineWidth, color());
    break;
  }
  case PhPlotStyle::Area: {
    PhDrawing::Mark band;
    band.kind = PhDrawing::Mark::Kind::Band;
    band.color = color();
    for (const Sample &sample : samples) {
      if (!std::isfinite(sample.value)) {
        drawing.add(band);
        band.points.clear();
        continue;
      }
      const PhVector2f here{sample.x, heightOf(sample.value)};
      if (!band.points.empty()) {
        // Through the ground, it is nothing there.
        const PhVector2f before = band.points[band.points.size() - 2];
        const float a = before.y() - ground, b = here.y() - ground;
        if (a * b < 0.0f) {
          const float x = before.x() + (here.x() - before.x()) * a / (a - b);
          band.points.emplace_back(x, ground);
          band.points.emplace_back(x, ground);
        }
      }
      band.points.push_back(here);
      band.points.emplace_back(here.x(), ground);
    }
    drawing.add(std::move(band));
    break;
  }
  case PhPlotStyle::Bars: {
    const float room = std::abs(_size.x()) / static_cast<float>(samples.size());
    for (const Sample &sample : samples) {
      if (!std::isfinite(sample.value))
        continue;
      const float top = heightOf(sample.value);
      drawing.rect({sample.x, (top + ground) * 0.5f},
                   {room * (reduced ? 1.0f : 0.8f), top - ground}, color());
    }
    break;
  }
  case PhPlotStyle::Dots:
    for (const Sample &sample : samples)
      if (std::isfinite(sample.value))
        drawing.ellipse({sample.x, heightOf(sample.value)},
                        {_lineWidth, _lineWidth}, color());
    break;
  }
  return problem;
}

// --- Draw Text ---------------------------------------------------------------

PhDrawTextNode::PhDrawTextNode() {
  setName("Draw Text");
  addInput("texts", "any");
  for (const char *pin : {"points", "x", "y", "turn", "colors"})
    addInput(pin, "channels");
}
PhDrawTextNode::~PhDrawTextNode() = default;

void PhDrawTextNode::setText(const std::string &text) {
  change(_text, text, "text");
}
void PhDrawTextNode::setHeight(float height) {
  change(_height, std::max(0.0f, height), "height");
}
void PhDrawTextNode::setAlign(PhTextAlign align) {
  change(_align, align, "align");
}

std::string PhDrawTextNode::draw(PhDrawing &drawing) {
  std::string problem;
  std::vector<std::string> texts;
  if (const PhVariant &value = findInput("texts")->value();
      value.isValid() && !value.isNull()) {
    // A text is one, though it may be written like a list.
    if (value.isObjectRef() && phIsStructured(value))
      for (const PhVariant &item : phItemsOf(value))
        texts.push_back(phValueText(item));
    else
      texts.push_back(phValueText(value));
    if (texts.empty())
      return problem;
  } else {
    texts.push_back(_text);
  }
  const auto places =
      placesOf(*this, problem).value_or(std::vector<PhVector2f>(1, {0, 0}));
  const auto turn = numbersOf(*this, "turn", problem);
  const std::vector<PhColor> colors = colorsOf(*this, color(), problem);
  if (places.size() > kMostMarks && problem.empty())
    problem = tooMany(places.size());
  for (size_t i = 0; i < std::min(places.size(), kMostMarks); ++i)
    drawing.text(texts[i % texts.size()], places[i], _height,
                 colors[i % colors.size()], _align, at(turn, i, 0.0f));
  return problem;
}

// --- Draw Stroke -------------------------------------------------------------

PhDrawStrokeNode::PhDrawStrokeNode() {
  setName("Draw Stroke");
  addInput("down", "bool");
  for (const char *pin : {"points", "x", "y"})
    addInput(pin, "channels");
}
PhDrawStrokeNode::~PhDrawStrokeNode() = default;

void PhDrawStrokeNode::setLineWidth(float width) {
  change(_lineWidth, std::max(0.0f, width), "lineWidth");
}

void PhDrawStrokeNode::onStart() {
  PhGraphNode::onStart();
  _down = false;
}

std::string PhDrawStrokeNode::draw(PhDrawing &drawing) {
  std::string problem;
  const auto places = placesOf(*this, problem);
  const bool down = findInput("down")->value().toBool() && places &&
                    !places->empty() && std::isfinite(places->front().x()) &&
                    std::isfinite(places->front().y());
  const bool began = down && !std::exchange(_down, down);
  _down = down;
  if (!down)
    return problem;
  const PhVector2f here = places->front();
  if (began)
    drawing.line({here}, _lineWidth, color());
  else if (here != _last)
    drawing.line({_last, here}, _lineWidth, color());
  _last = here;
  return problem;
}

// --- Reshape Line ------------------------------------------------------------

PhReshapeLineNode::PhReshapeLineNode() {
  setName("Reshape Line");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  for (const char *pin : {"points", "x", "y", "line"})
    addInput(pin, "channels");
  for (const char *pin : {"points", "line", "turn", "lengths"})
    addOutput(pin, "tensor");
}
PhReshapeLineNode::~PhReshapeLineNode() = default;

template <typename T>
void PhReshapeLineNode::change(T &field, const T &value, const char *name) {
  if (field == value)
    return;
  field = value;
  notifyPropertyChanged(name);
}
void PhReshapeLineNode::setClosed(bool closed) {
  change(_closed, closed, "closed");
}
void PhReshapeLineNode::setSmoothing(float radius) {
  change(_smoothing, std::max(0.0f, radius), "smoothing");
}
void PhReshapeLineNode::setTolerance(float distance) {
  change(_tolerance, std::max(0.0f, distance), "tolerance");
}
void PhReshapeLineNode::setSpacing(float distance) {
  change(_spacing, std::max(0.0f, distance), "spacing");
}
void PhReshapeLineNode::setCount(int count) {
  change(_count, std::clamp(count, 0, static_cast<int>(PhPolyline::MostPoints)),
         "count");
}

void PhReshapeLineNode::process() {
  // Of one node: more than this is a spacing set by mistake.
  constexpr size_t kMostPoints = 1000000;
  constexpr float kNone = std::numeric_limits<float>::quiet_NaN();

  std::vector<float> points, turns, lengths;
  std::vector<double> numbers;
  std::string problem;
  const auto places = placesOf(*this, problem);
  const auto of = numbersOf(*this, "line", problem);
  if (!places && problem.empty())
    problem = "Connect the places the line goes through.";
  const auto lines =
      places ? linesOf(places->size(), of, problem) : std::nullopt;

  const auto put = [&](const PhVector2f &point, float turn, double number) {
    points.insert(points.end(), {point.x(), point.y()});
    turns.push_back(turn);
    numbers.push_back(number);
  };
  // Adds a line, or what is of it between two places that are none.
  const auto add = [&](PhPolyline::Points piece, bool closed, double number) {
    piece = PhPolyline::smoothed(piece, closed, _smoothing);
    piece = PhPolyline::simplified(piece, closed, _tolerance);
    if (_count > 0)
      piece = PhPolyline::resampled(piece, closed, static_cast<size_t>(_count));
    else if (_spacing > 0.0f)
      piece = PhPolyline::resampled(
          piece, closed, PhPolyline::countFor(piece, closed, _spacing));
    if (turns.size() + piece.size() > kMostPoints)
      return false;
    const std::vector<float> ways = PhPolyline::turns(piece, closed);
    for (size_t i = 0; i < piece.size(); ++i)
      put(piece[i], ways[i], number);
    lengths.back() += static_cast<float>(PhPolyline::length(piece, closed));
    return true;
  };

  bool isWhole = true;
  for (size_t i = 0; lines && isWhole && i < lines->places.size(); ++i) {
    std::vector<PhPolyline::Points> pieces(1);
    bool broken = false;
    for (const size_t place : lines->places[i]) {
      const PhVector2f &point = (*places)[place];
      if (std::isfinite(point.x()) && std::isfinite(point.y())) {
        pieces.back().push_back(point);
        continue;
      }
      broken = true;
      if (!pieces.back().empty())
        pieces.emplace_back();
    }
    if (pieces.back().empty())
      pieces.pop_back();
    lengths.push_back(0.0f);
    for (size_t k = 0; isWhole && k < pieces.size(); ++k) {
      PhPolyline::Points &piece = pieces[k];
      bool closed = _closed && !broken;
      // Some give the first point of what is closed again.
      if (closed && piece.size() > 1 && piece.front() == piece.back())
        piece.pop_back();
      closed = closed && piece.size() > 2;
      if (k > 0)
        put({kNone, kNone}, kNone, lines->numbers[i]);
      isWhole = add(std::move(piece), closed, lines->numbers[i]);
    }
  }
  if (!isWhole && problem.empty())
    problem = std::format("It makes more than {} points: the rest is left out.",
                          kMostPoints);

  if (problem.empty())
    _status.ok(std::format("{} points.", turns.size()));
  else
    _status.warning(problem);
  const auto count = static_cast<int64_t>(turns.size());
  const auto give = [&](const char *pin, std::shared_ptr<PhTensor> tensor) {
    findOutput(pin)->setValue(count ? PhVariant(std::move(tensor))
                                    : PhVariant());
  };
  give("points", PhTensor::fromFloats({count, 2}, points.data()));
  // As they came in, which may be the long numbers of a tracker.
  auto line = PhTensor::zeros({count}, PhTensorDType::Float64);
  if (count)
    std::ranges::copy(numbers, line->doubleData());
  give("line", std::move(line));
  give("turn", PhTensor::fromFloats({count}, turns.data()));
  give("lengths", PhTensor::fromFloats({static_cast<int64_t>(lengths.size())},
                                       lengths.data()));
}

PH_REGISTRATION {
  PhType<PhDrawingNode>("DrawingNode")
      .module("Graph")
      .base<PhGraphNode>()
      .property("color", &PhDrawingNode::color, &PhDrawingNode::setColor)
      .readOnlyProperty("status", &PhDrawingNode::status);

  PhEnum<PhDrawnShape>("DrawnShape")
      .module("Graph")
      .value("Circle", PhDrawnShape::Circle)
      .value("Rectangle", PhDrawnShape::Rectangle)
      .value("Polygon", PhDrawnShape::Polygon)
      .value("Star", PhDrawnShape::Star);
  using Shapes = PhDrawShapesNode;
  PhType<Shapes>("DrawShapesNode")
      .module("Graph")
      .constructor<>()
      .base<PhDrawingNode>()
      .typeMeta(PhMeta::Category, "Drawing")
      .typeMeta(PhMeta::Label, "Draw Shapes")
      .typeMeta(PhMeta::Description,
                "Circles, rectangles, polygons or stars, one at each place: x "
                "and y in pixels from the top-left, or points with both. Lists "
                "of sizes, turns and colours give each its own. from and to "
                "are the angles a circle is drawn between. Show Drawing puts "
                "it on a layer.")
      .property("shape", &Shapes::shape, &Shapes::setShape)
      .property("sides", &Shapes::sides, &Shapes::setSides)
      .meta(PhMeta::Min, 3)
      .meta(PhMeta::Max, 100)
      .meta(PhMeta::Description, "Of a polygon. Of a star, its points.")
      .property("size", &Shapes::size, &Shapes::setSize)
      .meta(PhMeta::Description, "Where width and height say nothing.")
      .property("lineWidth", &Shapes::lineWidth, &Shapes::setLineWidth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "Of the line around it. 0 fills it instead.")
      .property("corner", &Shapes::corner, &Shapes::setCorner)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "How round the corners of a rectangle are.");

  using Line = PhDrawLineNode;
  PhType<Line>("DrawLineNode")
      .module("Graph")
      .constructor<>()
      .base<PhDrawingNode>()
      .typeMeta(PhMeta::Category, "Drawing")
      .typeMeta(PhMeta::Label, "Draw Line")
      .typeMeta(PhMeta::Description,
                "A line through places: x and y in pixels from the top-left, "
                "or points with both. It is broken where one is no number. "
                "With a number for each place at line it is many: the outlines "
                "of Find Blobs, or the ways of all that is tracked. Lists of "
                "colours and widths are for each place, or for each line. from "
                "and to are the part of its length that is seen, 0 to 1.")
      .property("lineWidth", &Line::lineWidth, &Line::setLineWidth)
      .meta(PhMeta::Min, 0)
      .property("closed", &Line::closed, &Line::setClosed)
      .property("filled", &Line::filled, &Line::setFilled)
      .meta(PhMeta::Description, "What is inside of it, and no line.")
      .property("smooth", &Line::smooth, &Line::setSmooth)
      .meta(PhMeta::Description, "A curve through the places.")
      .property("dash", &Line::dash, &Line::setDash)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How long each piece of a dashed line is, in pixels. 0 is one "
            "line. A changing dashOffset has it run.")
      .property("gap", &Line::gap, &Line::setGap)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How much is left out between two pieces, in pixels. 0 is one "
            "line.");

  PhEnum<PhPlotStyle>("PlotStyle")
      .module("Graph")
      .value("Line", PhPlotStyle::Line)
      .value("Area", PhPlotStyle::Area)
      .value("Bars", PhPlotStyle::Bars)
      .value("Dots", PhPlotStyle::Dots);
  using Plot = PhDrawPlotNode;
  PhType<Plot>("DrawPlotNode")
      .module("Graph")
      .constructor<>()
      .base<PhDrawingNode>()
      .typeMeta(PhMeta::Category, "Drawing")
      .typeMeta(PhMeta::Label, "Draw Plot")
      .typeMeta(PhMeta::Description,
                "The numbers of a list from left to right in a box: readings, "
                "a spectrum, or a sound as Audio to List gives it.")
      .property("style", &Plot::style, &Plot::setStyle)
      .property("position", &Plot::position, &Plot::setPosition)
      .meta(PhMeta::Description, "The top-left corner of the box.")
      .property("size", &Plot::size, &Plot::setSize)
      .property("minimum", &Plot::minimum, &Plot::setMinimum)
      .meta(PhMeta::Description, "The number at the bottom of the box.")
      .property("maximum", &Plot::maximum, &Plot::setMaximum)
      .property("autoRange", &Plot::autoRange, &Plot::setAutoRange)
      .meta(PhMeta::Description,
            "From the least number there is to the most, instead.")
      .property("lineWidth", &Plot::lineWidth, &Plot::setLineWidth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "Of the line, or across a dot.");

  using Text = PhDrawTextNode;
  PhType<Text>("DrawTextNode")
      .module("Graph")
      .constructor<>()
      .base<PhDrawingNode>()
      .typeMeta(PhMeta::Category, "Drawing")
      .typeMeta(PhMeta::Label, "Draw Text")
      .typeMeta(PhMeta::Description,
                "A text, or one at each place. The place is half way up it, "
                "and where it is aligned to.")
      .property("text", &Text::text, &Text::setText)
      .meta(PhMeta::Description, "Where texts is not connected.")
      .property("height", &Text::height, &Text::setHeight)
      .meta(PhMeta::Min, 0)
      .property("align", &Text::align, &Text::setAlign);

  using Stroke = PhDrawStrokeNode;
  PhType<Stroke>("DrawStrokeNode")
      .module("Graph")
      .constructor<>()
      .base<PhDrawingNode>()
      .typeMeta(PhMeta::Category, "Drawing")
      .typeMeta(PhMeta::Label, "Draw Stroke")
      .typeMeta(PhMeta::Description,
                "The way a pen has gone since the last time, while it is down. "
                "With held and position of Touch, and a Show Drawing that "
                "keeps, a finger draws on the layer.")
      .property("lineWidth", &Stroke::lineWidth, &Stroke::setLineWidth)
      .meta(PhMeta::Min, 0);

  using Reshape = PhReshapeLineNode;
  PhType<Reshape>("ReshapeLineNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Drawing")
      .typeMeta(PhMeta::Label, "Reshape Line")
      .typeMeta(PhMeta::Description,
                "Other places for a line to go through: smoother, fewer, or "
                "the same way apart, in this order. It takes places as Draw "
                "Line does, many lines at once with a number for each place at "
                "line, and gives points and line for it. turn is where the "
                "line goes at each point, for shapes along it, and lengths has "
                "a number for each line, in pixels.")
      .property("closed", &Reshape::closed, &Reshape::setClosed)
      .meta(PhMeta::Description, "Goes on from the last place to the first.")
      .property("smoothing", &Reshape::smoothing, &Reshape::setSmoothing)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How far along the line, to both sides, each place is the average "
            "of, in pixels. 0 leaves it as it is.")
      .property("tolerance", &Reshape::tolerance, &Reshape::setTolerance)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Leaves out the points the line does without, going no further "
            "than this from them, in pixels. 0 keeps them all.")
      .property("spacing", &Reshape::spacing, &Reshape::setSpacing)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Points about this far apart, in pixels. 0 leaves them where they "
            "are.")
      .property("count", &Reshape::count, &Reshape::setCount)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, static_cast<int>(PhPolyline::MostPoints))
      .meta(PhMeta::Description,
            "As many points for each line, the same way apart, whatever "
            "spacing says. 0 goes by spacing.")
      .readOnlyProperty("status", &Reshape::status);
}
