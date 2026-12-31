#include "core/PhGeometryFormula.hpp"

#include "core/PhGeometryModify.hpp"

#include <algorithm>
#include <format>
#include <utility>

using Part = PhGeometryPart;

namespace {

// A name's value for each of the part, or one for all.
struct Source {
  std::vector<float> numbers; // `width` for each
  int width = 1;
  std::optional<PhExpressionValue> forAll;

  PhExpressionValue at(size_t index) const {
    if (forAll)
      return *forAll;
    PhExpressionValue value;
    value.width = width;
    for (int i = 0; i < width; ++i)
      value.v[size_t(i)] = numbers[index * size_t(width) + size_t(i)];
    return value;
  }
};

Source sourceOf(const PhGeometryColumn &column) {
  Source source;
  source.width = column.width();
  const size_t count = column.count();
  source.numbers.reserve(count * size_t(source.width));
  for (size_t i = 0; i < count; ++i) {
    float numbers[4];
    column.read(i, numbers);
    source.numbers.insert(source.numbers.end(), numbers,
                          numbers + source.width);
  }
  return source;
}

Source sourceOf(const std::vector<PhVector3f> &all) {
  Source source;
  source.width = 3;
  source.numbers.reserve(all.size() * 3);
  for (const PhVector3f &each : all)
    source.numbers.insert(source.numbers.end(), {each.x(), each.y(), each.z()});
  return source;
}

// The mean of those that `to` says go together.
template <typename Pairs>
Source mean(const Source &from, size_t count, const Pairs &pairs) {
  Source source;
  source.width = from.width;
  const auto width = size_t(from.width);
  source.numbers.assign(count * width, 0.0f);
  std::vector<uint32_t> found(count, 0);
  pairs([&](size_t of, size_t to) {
    for (size_t i = 0; i < width; ++i)
      source.numbers[to * width + i] += from.numbers[of * width + i];
    ++found[to];
  });
  for (size_t to = 0; to < count; ++to)
    if (found[to] > 1)
      for (size_t i = 0; i < width; ++i)
        source.numbers[to * width + i] /= float(found[to]);
  return source;
}

// The values of another part, as this one has them.
Source carried(const PhGeometry &geometry, const Source &from, Part of,
               Part to) {
  return mean(from, geometry.count(to), [&](const auto &pair) {
    for (size_t face = 0; face < geometry.faceCount(); ++face)
      for (size_t c = geometry.starts()[face]; c < geometry.starts()[face + 1];
           ++c) {
        const auto placeIn = [&](Part part) -> size_t {
          return part == Part::Points    ? geometry.corners()[c]
                 : part == Part::Corners ? c
                                         : face;
        };
        pair(placeIn(of), placeIn(to));
      }
  });
}

std::optional<Source> columnNamed(const PhGeometry &geometry, Part part,
                                  const std::string &name) {
  const auto usable = [&](Part of) {
    const PhGeometryColumn *column = geometry.column(of, name);
    return column && column->width() > 0 ? column : nullptr;
  };
  if (const auto *own = usable(part))
    return sourceOf(*own);
  if (part == Part::Copies)
    return std::nullopt;
  for (const Part other : {Part::Points, Part::Corners, Part::Faces})
    if (const auto *its = other == part ? nullptr : usable(other))
      return carried(geometry, sourceOf(*its), other, part);
  return std::nullopt;
}

std::optional<Source> builtIn(const PhGeometry &geometry, Part part,
                              const std::string &name) {
  const size_t count = geometry.count(part);
  const auto each = [&](const auto &of) {
    Source source;
    source.numbers.reserve(count);
    for (size_t i = 0; i < count; ++i)
      source.numbers.push_back(static_cast<float>(of(i)));
    return source;
  };
  if (name == "index")
    return each([](size_t i) { return i; });
  if (name == "count") {
    Source source;
    source.forAll = PhExpressionValue(double(count));
    return source;
  }
  if (name == "position") {
    if (part == Part::Copies) {
      std::vector<PhVector3f> at;
      for (const auto &copy : geometry.copies())
        at.emplace_back(copy.place(0, 3), copy.place(1, 3), copy.place(2, 3));
      return sourceOf(at);
    }
    if (part == Part::Faces)
      return sourceOf(PhGeometryModify::facingOf(geometry).middles);
    const Source points = sourceOf(std::vector<PhVector3f>(
        geometry.positions().begin(), geometry.positions().end()));
    return part == Part::Points ? points
                                : carried(geometry, points, Part::Points, part);
  }
  if (name == "normal") {
    if (part == Part::Faces)
      return sourceOf(PhGeometryModify::facingOf(geometry).normals);
    if (part == Part::Points)
      return sourceOf(PhGeometryModify::pointNormals(geometry));
    if (part == Part::Corners)
      return carried(geometry,
                     sourceOf(PhGeometryModify::facingOf(geometry).normals),
                     Part::Faces, part);
  }
  if (name == "area" && part == Part::Faces) {
    Source source;
    source.numbers = PhGeometryModify::facingOf(geometry).areas;
    return source;
  }
  return std::nullopt;
}

std::string knownIn(const PhGeometry &geometry, Part part,
                    const PhGeometryFormula::Given &given) {
  std::string all = "position, normal, index, count";
  if (part == Part::Faces)
    all += ", area";
  for (const PhGeometryColumn &column : geometry.columns(part))
    if (column.name != "normal")
      all += ", " + column.name;
  for (const auto &[name, value] : given)
    all += ", " + name;
  return all;
}

} // namespace

PhGeometryFormula::PhGeometryFormula(std::string_view text) : _formula(text) {}

std::optional<std::vector<PhExpressionValue>>
PhGeometryFormula::evaluated(const PhGeometry &geometry, PhGeometryPart part,
                             const Given &given, std::string *error) const {
  const auto fail = [&](std::string why) {
    if (error)
      *error = std::move(why);
    return std::nullopt;
  };
  if (!_formula.error().empty())
    return fail(_formula.error());
  if (!_formula.references().empty())
    return fail("A formula here knows nothing of the scene: take the value in "
                "with a Graph Input");
  std::vector<Source> sources;
  for (const std::string &name : _formula.names()) {
    // The way a face faces is that of the face, whatever its corners have.
    auto source = part == Part::Faces && name == "normal"
                      ? builtIn(geometry, part, name)
                      : columnNamed(geometry, part, name);
    if (!source)
      source = builtIn(geometry, part, name);
    if (!source)
      if (const auto value = given.find(name); value != given.end()) {
        source.emplace();
        source->forAll = value->second;
      }
    if (!source)
      return fail(std::format("There is no \"{}\" here. There are {}", name,
                              knownIn(geometry, part, given)));
    sources.push_back(std::move(*source));
  }
  std::vector<PhExpressionValue> values;
  values.reserve(geometry.count(part));
  std::vector<PhExpressionValue> now(sources.size());
  std::string why;
  for (size_t i = 0; i < geometry.count(part); ++i) {
    for (size_t s = 0; s < sources.size(); ++s)
      now[s] = sources[s].at(i);
    auto value = _formula.evaluate(now, &why);
    if (!value)
      return fail(why);
    if (!value->isFinite())
      value->v = {};
    values.push_back(*value);
  }
  return values;
}

std::optional<std::vector<float>>
PhGeometryFormula::numbers(const PhGeometry &geometry, PhGeometryPart part,
                           const Given &given, std::string *error) const {
  const auto all = evaluated(geometry, part, given, error);
  if (!all)
    return std::nullopt;
  std::vector<float> numbers;
  numbers.reserve(all->size());
  for (const PhExpressionValue &value : *all) {
    if (value.width != 1) {
      if (error)
        *error = "One number is wanted here, and this gives several";
      return std::nullopt;
    }
    numbers.push_back(static_cast<float>(value.v[0]));
  }
  return numbers;
}

std::optional<PhGeometry::Values>
PhGeometryFormula::values(const PhGeometry &geometry, PhGeometryPart part,
                          const Given &given, std::string *error) const {
  const auto all = evaluated(geometry, part, given, error);
  if (!all)
    return std::nullopt;
  int width = 1;
  for (const PhExpressionValue &value : *all)
    width = std::max(width, value.width);
  const auto as = [&](const auto &make) {
    std::vector<decltype(make(all->front()))> values;
    values.reserve(all->size());
    for (const PhExpressionValue &value : *all)
      values.push_back(make(value));
    return PhGeometry::Values(std::move(values));
  };
  const auto f = [](double number) { return static_cast<float>(number); };
  switch (width) {
  case 1:
    return as([&](const auto &value) { return f(value.v[0]); });
  case 2:
    return as([&](const auto &value) {
      return PhVector2f(f(value.v[0]), f(value.v[1]));
    });
  case 3:
    return as([&](const auto &value) {
      return PhVector3f(f(value.v[0]), f(value.v[1]), f(value.v[2]));
    });
  default:
    return as([&](const auto &value) {
      return PhVector4f(f(value.v[0]), f(value.v[1]), f(value.v[2]),
                        f(value.v[3]));
    });
  }
}
