#include "core/PhGeometry.hpp"

#include <algorithm>
#include <array>
#include <type_traits>
#include <utility>

namespace {

template <typename T>
std::shared_ptr<const std::vector<T>> shared(std::vector<T> values) {
  return std::make_shared<const std::vector<T>>(std::move(values));
}

template <typename T> constexpr int kWidth = 1;
template <> constexpr int kWidth<PhVector2f> = 2;
template <> constexpr int kWidth<PhVector3f> = 3;
template <> constexpr int kWidth<PhVector4f> = 4;
template <> constexpr int kWidth<std::string> = 0;

template <typename T> bool same(const T &a, const T &b) {
  return a == b || *a == *b;
}

} // namespace

// ── A column ─────────────────────────────────────────────────────────────────

size_t PhGeometryColumn::count() const {
  return std::visit([](const auto &all) { return all.size(); }, *values);
}

size_t PhGeometryColumn::bytes() const {
  return std::visit(
      [](const auto &all) {
        size_t bytes = all.size() * sizeof(all[0]);
        if constexpr (std::is_same_v<decltype(all[0]), const std::string &>)
          for (const std::string &text : all)
            bytes += text.capacity();
        return bytes;
      },
      *values);
}

int PhGeometryColumn::width() const {
  return std::visit(
      [](const auto &all) { return kWidth<std::decay_t<decltype(all[0])>>; },
      *values);
}

void PhGeometryColumn::read(size_t index, float (&numbers)[4]) const {
  std::ranges::fill(numbers, 0.0f);
  std::visit(
      [&](const auto &all) {
        using T = std::decay_t<decltype(all[0])>;
        if constexpr (std::is_arithmetic_v<T>)
          numbers[0] = static_cast<float>(all[index]);
        else if constexpr (!std::is_same_v<T, std::string>)
          for (int i = 0; i < kWidth<T>; ++i)
            numbers[i] = all[index][i];
      },
      *values);
}

// ── All of it ────────────────────────────────────────────────────────────────

PhGeometry::PhGeometry()
    : _positions(shared<PhVector3f>({})), _corners(shared<uint32_t>({})),
      _starts(shared<uint32_t>({0})), _kinds(shared<FaceKind>({})),
      _copies(shared<Copy>({})), _shapes(shared<Ref>({})) {}

size_t PhGeometry::count(Part part) const {
  switch (part) {
  case Part::Points:
    return pointCount();
  case Part::Corners:
    return cornerCount();
  case Part::Faces:
    return faceCount();
  case Part::Copies:
    return copyCount();
  }
  return 0;
}

const PhGeometryColumn *PhGeometry::column(Part part,
                                           std::string_view name) const {
  const auto &all = columns(part);
  const auto found = std::ranges::find(all, name, &PhGeometryColumn::name);
  return found == all.end() ? nullptr : &*found;
}

void PhGeometry::setPositions(std::vector<PhVector3f> positions) {
  if (positions.size() != pointCount())
    _columns[size_t(Part::Points)].clear();
  _positions = shared(std::move(positions));
}

void PhGeometry::setFaces(std::vector<uint32_t> corners,
                          std::vector<uint32_t> starts,
                          std::vector<FaceKind> kinds) {
  if (starts.empty())
    starts.push_back(0);
  if (corners.size() != cornerCount())
    _columns[size_t(Part::Corners)].clear();
  if (starts.size() != _starts->size())
    _columns[size_t(Part::Faces)].clear();
  if (std::ranges::all_of(kinds,
                          [](FaceKind k) { return k == FaceKind::Polygon; }))
    kinds.clear();
  _corners = shared(std::move(corners));
  _starts = shared(std::move(starts));
  _kinds = shared(std::move(kinds));
}

void PhGeometry::setCopies(std::vector<Copy> copies, std::vector<Ref> shapes) {
  if (copies.size() != copyCount())
    _columns[size_t(Part::Copies)].clear();
  _copies = shared(std::move(copies));
  _shapes = shared(std::move(shapes));
}

bool PhGeometry::setColumn(Part part, std::string_view name, Values values) {
  return setColumn(
      part, PhGeometryColumn{std::string(name), std::make_shared<const Values>(
                                                    std::move(values))});
}

bool PhGeometry::setColumn(Part part, PhGeometryColumn column) {
  if (column.name.empty() || column.count() != count(part))
    return false;
  auto &all = _columns[size_t(part)];
  const auto found =
      std::ranges::find(all, column.name, &PhGeometryColumn::name);
  if (found == all.end())
    all.push_back(std::move(column));
  else
    *found = std::move(column);
  return true;
}

void PhGeometry::removeColumn(Part part, std::string_view name) {
  std::erase_if(_columns[size_t(part)],
                [&](const auto &each) { return each.name == name; });
}

size_t PhGeometry::bytes() const {
  size_t bytes = sizeof(*this) + _positions->size() * sizeof(PhVector3f) +
                 (_corners->size() + _starts->size()) * sizeof(uint32_t) +
                 _kinds->size() + _copies->size() * sizeof(Copy);
  for (const auto &part : _columns)
    for (const PhGeometryColumn &column : part)
      bytes += column.bytes();
  for (const Ref &shape : *_shapes)
    bytes += shape->bytes();
  return bytes;
}

bool PhGeometry::isSameAs(const PhGeometry &other) const {
  if (!same(_positions, other._positions) || !same(_corners, other._corners) ||
      !same(_starts, other._starts) || !same(_kinds, other._kinds) ||
      _copies->size() != other._copies->size() ||
      _shapes->size() != other._shapes->size())
    return false;
  for (size_t i = 0; i < _copies->size(); ++i)
    if ((*_copies)[i].shape != (*other._copies)[i].shape ||
        (*_copies)[i].place.toEigen() != (*other._copies)[i].place.toEigen())
      return false;
  for (size_t i = 0; i < _shapes->size(); ++i)
    if (!(*_shapes)[i]->isSameAs(*(*other._shapes)[i]))
      return false;
  for (size_t part = 0; part < std::size(_columns); ++part) {
    if (_columns[part].size() != other._columns[part].size())
      return false;
    for (const PhGeometryColumn &column : _columns[part]) {
      const PhGeometryColumn *its =
          other.column(static_cast<Part>(part), column.name);
      if (!its || !same(column.values, its->values))
        return false;
    }
  }
  return true;
}
