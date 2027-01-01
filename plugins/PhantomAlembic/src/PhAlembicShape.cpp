#include "PhAlembicShape.hpp"

#include "core/PhGeometry.hpp"
#include "core/PhGeometryModify.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>

#include <Alembic/AbcGeom/All.h>

using namespace Alembic::AbcGeom;

namespace {

constexpr uint32_t kNone = UINT32_MAX;
// Faces that meet at less than this look like one surface, where the file does
// not say how they face.
const float kSmoothBelow = std::cos(60.0f * 3.14159265f / 180.0f);
// How many moments are looked at for which corners face the same way.
constexpr size_t kLooks = 5;

ISampleSelector at(double time) { return ISampleSelector(time); }

// The first, the last and some between.
std::vector<double> looksAt(const std::vector<double> &times) {
  if (times.empty())
    return {0.0};
  std::vector<double> looks;
  for (size_t i = 0; i < kLooks; ++i) {
    const double time = times[i * (times.size() - 1) / (kLooks - 1)];
    if (looks.empty() || looks.back() != time)
      looks.push_back(time);
  }
  return looks;
}

// Where a value of each part of a mesh is.
struct Corner {
  uint32_t corner, point, face;
};

uint32_t slotOf(GeometryScope scope, const Corner &at) {
  switch (scope) {
  case kUniformScope:
    return at.face;
  case kVaryingScope:
  case kVertexScope:
    return at.point;
  case kFacevaryingScope:
    return at.corner;
  default:
    return 0;
  }
}

// The values of a param at one time, some of them by index.
template <class Param> struct Values {
  using Value = typename Param::value_type;

  Values() = default;
  Values(Param &param, double time) : scope(param.getScope()) {
    values = param.getValueProperty().getValue(at(time));
    if (param.isIndexed())
      indices = param.getIndexProperty().getValue(at(time));
  }

  size_t count() const {
    return indices ? indices->size() : values ? values->size() : 0;
  }
  const Value *find(uint32_t slot) const {
    if (slot >= count())
      return nullptr;
    const size_t place = indices ? (*indices)[slot] : slot;
    return place < values->size() ? &(*values)[place] : nullptr;
  }
  const Value *find(const Corner &at) const { return find(slotOf(scope, at)); }

  GeometryScope scope = kUnknownScope;
  decltype(std::declval<Param &>().getValueProperty().getValue()) values;
  UInt32ArraySamplePtr indices;
};

// The colours of a shape, as three numbers or four.
class Colors {
public:
  Colors() = default;
  explicit Colors(const ICompoundProperty &params) {
    if (!params.valid())
      return;
    // One that is called as Houdini, Blender and Maya call theirs, rather than
    // any.
    int most = 0;
    const PropertyHeader *best = nullptr;
    for (size_t i = 0; i < params.getNumProperties(); ++i) {
      const PropertyHeader &header = params.getPropertyHeader(i);
      const std::string &name = header.getName();
      const bool isCalledSo = name == "Cd" || name == "displayColor" ||
                              name == "color" || name == "Col" ||
                              name == "Color" || name == "colorSet1";
      const bool isColor =
          IC3fGeomParam::matches(header) || IC4fGeomParam::matches(header);
      const bool isLikeOne = IC3fGeomParam::matches(header, kNoMatching) ||
                             IC4fGeomParam::matches(header, kNoMatching);
      const int fits = isCalledSo && isLikeOne ? 2 : isColor ? 1 : 0;
      if (fits > most) {
        most = fits;
        best = &header;
      }
    }
    if (!best)
      return;
    const Argument any(kNoMatching);
    if (IC3fGeomParam::matches(*best, kNoMatching))
      _three = IC3fGeomParam(params, best->getName(), any);
    else
      _four = IC4fGeomParam(params, best->getName(), any);
  }

  bool valid() const { return _three.valid() || _four.valid(); }
  bool moves() const {
    return (_three.valid() && !_three.isConstant()) ||
           (_four.valid() && !_four.isConstant());
  }
  template <class Look> void look(const Look &look) const {
    if (_three.valid())
      look(_three);
    else if (_four.valid())
      look(_four);
  }

  struct Sample {
    Values<IC3fGeomParam> three;
    Values<IC4fGeomParam> four;
    PhColor of(const Corner &at) const {
      if (const auto *c = three.find(at))
        return PhColor(c->x, c->y, c->z, 1.0f);
      if (const auto *c = four.find(at))
        return PhColor(c->r, c->g, c->b, c->a);
      return PhColor(1.0f, 1.0f, 1.0f, 1.0f);
    }
  };
  Sample sample(double time) const {
    Sample out;
    auto three = _three;
    auto four = _four;
    if (three.valid())
      out.three = Values<IC3fGeomParam>(three, time);
    else if (four.valid())
      out.four = Values<IC4fGeomParam>(four, time);
    return out;
  }

private:
  IC3fGeomParam _three;
  IC4fGeomParam _four;
};

// Gathers when the parts of a shape that move have a sample: as many as the one
// that has most.
class Times {
public:
  template <class Property> bool add(const Property &property) {
    if (!property.valid() || property.isConstant())
      return false;
    const size_t count = property.getNumSamples();
    if (count > _times.size()) {
      _times.clear();
      const auto sampling = property.getTimeSampling();
      for (size_t i = 0; i < count; ++i)
        _times.push_back(sampling->getSampleTime(static_cast<index_t>(i)));
      // Rising, whatever the file says.
      const auto [from, to] = std::ranges::unique(_times);
      _times.erase(from, to);
      if (!std::ranges::is_sorted(_times))
        std::ranges::sort(_times);
    }
    return true;
  }
  std::vector<double> take() {
    return _times.size() > 1 ? std::move(_times) : std::vector<double>();
  }

private:
  std::vector<double> _times;
};

std::vector<PhVector3f> placed(const P3fArraySample &points,
                               const PhAlembicFrame &frame) {
  std::vector<PhVector3f> out(points.size());
  for (size_t i = 0; i < out.size(); ++i)
    out[i] = frame.place(points[i]);
  return out;
}

// ── Meshes ───────────────────────────────────────────────────────────────────

// Triangles of a face, by places among its corners.
void triangulate(std::span<const PhVector3f> corners,
                 std::vector<uint32_t> &out) {
  const auto count = static_cast<uint32_t>(corners.size());
  out.clear();
  if (count < 3)
    return;
  if (count == 3) {
    out = {0, 1, 2};
    return;
  }
  if (count == 4) {
    const Eigen::Vector3f a = corners[0].toEigen(), b = corners[1].toEigen(),
                          c = corners[2].toEigen(), d = corners[3].toEigen();
    // From the other corner where this one would fold it over.
    if ((b - a).cross(c - a).dot((c - a).cross(d - a)) >= 0.0f)
      out = {0, 1, 2, 0, 2, 3};
    else
      out = {1, 2, 3, 1, 3, 0};
    return;
  }
  PhGeometry face;
  face.setPositions({corners.begin(), corners.end()});
  std::vector<uint32_t> all(count);
  std::iota(all.begin(), all.end(), 0u);
  face.setFaces(std::move(all), {0, count});
  PhGeometryModify::triangulate(face, 0, out);
}

// A mesh, or a cage that is to be rounded: that one is smooth all over.
template <class Schema, bool kIsCage> class MeshShape : public PhAlembicShape {
public:
  MeshShape(const ISchemaObject<Schema> &object, const PhAlembicFrame &frame)
      : PhAlembicShape(object.getName()), _schema(object.getSchema()),
        _frame(frame) {
    _uvs = _schema.getUVsParam();
    if constexpr (!kIsCage)
      _normals = _schema.getNormalsParam();
    _colors = Colors(_schema.getArbGeomParams());

    Times times;
    times.add(_schema.getPositionsProperty());
    if (_normals.valid())
      times.add(_normals);
    _isWhole = times.add(_schema.getFaceCountsProperty());
    _isWhole |= times.add(_schema.getFaceIndicesProperty());
    if (_uvs.valid())
      _isWhole |= times.add(_uvs);
    _colors.look([&](const auto &param) { _isWhole |= times.add(param); });
    _times = times.take();
    _isWhole &= !_times.empty();

    std::vector<std::string> names;
    _schema.getFaceSetNames(names);
    for (const std::string &name : names)
      _sets.emplace_back(name, _schema.getFaceSet(name));
    findParts();
  }

protected:
  Ph3dDecodeTopology topology() const override {
    return Ph3dDecodeTopology::Triangles;
  }

  Layout layoutAt(const std::vector<double> &times) const override {
    const double time = times.front();
    const auto sample = _schema.getValue(at(time));
    Layout layout;
    layout.parts.resize(_parts.size());
    if (!sample.getPositions())
      return layout;
    const std::vector<PhVector3f> points =
        placed(*sample.getPositions(), _frame);
    const Faces faces = facesOf(time, points.size());
    const std::vector<int> partOf = partsAt(time, faces.count());

    // What each corner faces as.
    std::vector<Values<IN3fGeomParam>> normals;
    if (_normals.valid())
      for (const double look : times) {
        auto param = _normals;
        normals.emplace_back(param, look);
        if (!hasAll(normals.back(), faces, points.size())) {
          normals.clear();
          break;
        }
      }
    if (normals.empty()) {
      smooth(points, faces, layout);
      layout.faces = faces;
      layout.pointCount = points.size();
    }

    const auto uvs = [&] {
      auto param = _uvs;
      return param.valid() ? Values<IV2fGeomParam>(param, time)
                           : Values<IV2fGeomParam>();
    }();
    const Colors::Sample colors = _colors.sample(time);

    // The vertices at each point, one after the other.
    struct Chain {
      std::vector<uint32_t> first; // by point
      std::vector<uint32_t> next;  // by vertex
    };
    std::vector<Chain> chains(layout.parts.size());
    const auto facesAlike = [&](uint32_t a, uint32_t b) {
      if (a == b)
        return true;
      for (const auto &look : normals) {
        const auto *from = look.find(a), *to = look.find(b);
        if (!from || !to || !from->equalWithAbsError(*to, 1e-4f))
          return false;
      }
      return !normals.empty();
    };
    std::vector<uint32_t> vertices, triangles;
    std::vector<PhVector3f> places;
    for (uint32_t f = 0; f < faces.count(); ++f) {
      const uint32_t begin = faces.starts[f], end = faces.starts[f + 1];
      if (end - begin < 3 || partOf[f] < 0)
        continue;
      Part &part = layout.parts[partOf[f]];
      Chain &chain = chains[partOf[f]];
      if (chain.first.empty())
        chain.first.assign(points.size(), kNone);
      vertices.clear();
      places.clear();
      for (uint32_t c = begin; c < end; ++c) {
        const Corner corner{c, faces.points[c], f};
        const uint32_t slot = normals.empty()
                                  ? layout.cornerSlots[c]
                                  : slotOf(normals.front().scope, corner);
        const auto *uv = uvs.find(corner);
        // The file counts V up from the bottom; the engine down from the top.
        const PhVector2f texCoord =
            uv ? PhVector2f(uv->x, 1.0f - uv->y) : PhVector2f(0.0f, 0.0f);
        const PhColor color = colors.of(corner);
        uint32_t vertex = chain.first[corner.point];
        while (vertex != kNone && !(part.texCoords[vertex] == texCoord &&
                                    part.colors[vertex] == color &&
                                    facesAlike(part.normals[vertex], slot)))
          vertex = chain.next[vertex];
        if (vertex == kNone) {
          vertex = static_cast<uint32_t>(part.points.size());
          part.points.push_back(corner.point);
          part.normals.push_back(slot);
          part.texCoords.push_back(texCoord);
          part.colors.push_back(color);
          chain.next.push_back(
              std::exchange(chain.first[corner.point], vertex));
        }
        vertices.push_back(vertex);
        places.push_back(points[corner.point]);
      }
      // Clockwise in the file, which is how the engine has them once mirrored.
      triangulate(places, triangles);
      for (const uint32_t place : triangles)
        part.indices.push_back(vertices[place]);
    }
    return layout;
  }

  Places placesAt(double time, const Layout &layout) const override {
    Places out;
    const auto points = _schema.getPositionsProperty().getValue(at(time));
    if (!points)
      return out;
    out.points = placed(*points, _frame);
    if (layout.slotCount > 0) {
      const Faces &faces = layout.faces;
      out.normals.assign(layout.slotCount, PhVector3f(0.0f, 0.0f, 0.0f));
      // `facing` takes them as they are.
      if (out.points.size() != layout.pointCount)
        throw std::runtime_error(_name + " has another number of points later");
      for (uint32_t f = 0; f < faces.count(); ++f) {
        const PhVector3f way = facing(out.points, faces, f);
        for (uint32_t c = faces.starts[f]; c < faces.starts[f + 1]; ++c)
          out.normals[layout.cornerSlots[c]] += way;
      }
    } else if (_normals.valid()) {
      auto param = _normals;
      const Values<IN3fGeomParam> normals(param, time);
      out.normals.resize(normals.count(), PhVector3f(0.0f, 0.0f, 0.0f));
      for (uint32_t i = 0; i < out.normals.size(); ++i)
        if (const auto *normal = normals.find(i))
          out.normals[i] = _frame.way(*normal);
    }
    for (PhVector3f &normal : out.normals) {
      const float length = normal.norm();
      normal = length > 1e-20f ? PhVector3f(normal / length)
                               : PhVector3f(0.0f, 1.0f, 0.0f);
    }
    return out;
  }

private:
  // Throws for a file that names what it does not have.
  Faces facesOf(double time, size_t pointCount) const {
    const auto counts = _schema.getFaceCountsProperty().getValue(at(time));
    const auto indices = _schema.getFaceIndicesProperty().getValue(at(time));
    Faces faces;
    if (!counts || !indices)
      return faces;
    faces.starts.reserve(counts->size() + 1);
    size_t end = 0;
    for (size_t f = 0; f < counts->size(); ++f) {
      const int32_t count = (*counts)[f];
      if (count < 0 || (end += static_cast<size_t>(count)) > indices->size())
        throw std::runtime_error("the faces of " + _name +
                                 " have more corners than there are");
      faces.starts.push_back(static_cast<uint32_t>(end));
    }
    faces.points.resize(end);
    for (size_t c = 0; c < end; ++c) {
      const int32_t point = (*indices)[c];
      if (point < 0 || static_cast<size_t>(point) >= pointCount)
        throw std::runtime_error("a face of " + _name +
                                 " is at a point there is not");
      faces.points[c] = static_cast<uint32_t>(point);
    }
    return faces;
  }

  static bool hasAll(const Values<IN3fGeomParam> &normals, const Faces &faces,
                     size_t pointCount) {
    const size_t count = normals.count();
    switch (normals.scope) {
    case kUniformScope:
      return count >= faces.count();
    case kVaryingScope:
    case kVertexScope:
      return count >= pointCount;
    case kFacevaryingScope:
      return count >= faces.points.size();
    default:
      return false;
    }
  }

  // As long as the face is large (Newell). The file's order, mirrored.
  static PhVector3f facing(const std::vector<PhVector3f> &points,
                           const Faces &faces, uint32_t face) {
    const uint32_t begin = faces.starts[face], end = faces.starts[face + 1];
    Eigen::Vector3f sum = Eigen::Vector3f::Zero();
    if (end - begin < 3)
      return PhVector3f(sum);
    const Eigen::Vector3f from = points[faces.points[begin]].toEigen();
    for (uint32_t c = begin + 1; c + 1 < end; ++c)
      sum += (points[faces.points[c]].toEigen() - from)
                 .cross(points[faces.points[c + 1]].toEigen() - from);
    return PhVector3f(sum);
  }

  // Gives the corners at a point whose faces look like one surface one slot.
  static void smooth(const std::vector<PhVector3f> &points, const Faces &faces,
                     Layout &layout) {
    layout.cornerSlots.assign(faces.points.size(), 0);
    if (kIsCage) {
      layout.cornerSlots = faces.points;
      layout.slotCount = points.size();
      return;
    }
    std::vector<PhVector3f> ways(faces.count());
    std::vector<uint32_t> faceOf(faces.points.size());
    for (uint32_t f = 0; f < faces.count(); ++f) {
      const PhVector3f way = facing(points, faces, f);
      const float length = way.norm();
      ways[f] = length > 1e-20f ? PhVector3f(way / length) : way;
      std::fill(faceOf.begin() + faces.starts[f],
                faceOf.begin() + faces.starts[f + 1], f);
    }
    // The corners at each point.
    std::vector<uint32_t> starts(points.size() + 1, 0);
    for (const uint32_t point : faces.points)
      ++starts[point + 1];
    std::partial_sum(starts.begin(), starts.end(), starts.begin());
    std::vector<uint32_t> corners(faces.points.size()), used = starts;
    for (uint32_t c = 0; c < faces.points.size(); ++c)
      corners[used[faces.points[c]]++] = c;
    // More than that is the middle of a disk, all one.
    constexpr uint32_t kMost = 64;
    std::vector<uint32_t> group;
    for (size_t p = 0; p < points.size(); ++p) {
      const std::span here(corners.data() + starts[p],
                           starts[p + 1] - starts[p]);
      const auto count = static_cast<uint32_t>(here.size());
      group.resize(count);
      std::iota(group.begin(), group.end(), 0u);
      const auto root = [&](uint32_t i) {
        while (group[i] != i)
          i = group[i] = group[group[i]];
        return i;
      };
      for (uint32_t a = 1; a < count; ++a) {
        if (count > kMost) {
          group[a] = 0;
          continue;
        }
        for (uint32_t b = 0; b < a; ++b)
          if (ways[faceOf[here[a]]].toEigen().dot(
                  ways[faceOf[here[b]]].toEigen()) > kSmoothBelow)
            group[root(a)] = root(b);
      }
      for (uint32_t i = 0; i < count; ++i)
        if (root(i) == i)
          layout.cornerSlots[here[i]] =
              static_cast<uint32_t>(layout.slotCount++);
      for (uint32_t i = 0; i < count; ++i)
        layout.cornerSlots[here[i]] = layout.cornerSlots[here[root(i)]];
    }
  }

  // A file's sets as parts, and the faces that are in none as one more.
  void findParts() {
    if (_sets.empty())
      return;
    std::vector<size_t> faces(_sets.size() + 1);
    _parts.clear();
    for (const auto &[name, set] : _sets)
      _parts.push_back(name);
    _parts.emplace_back();
    _rest = static_cast<int>(_sets.size());
    for (const double look : looksAt(_times)) {
      const auto counts = _schema.getFaceCountsProperty().getValue(at(look));
      for (const int part : partsAt(look, counts ? counts->size() : 0))
        if (part >= 0)
          ++faces[part];
    }
    // Later there may be some in a set that is empty now, but not in one that
    // no face was in at any look: those go with the first there is.
    std::vector<std::string> parts;
    _partOfSet.assign(faces.size(), 0);
    for (size_t i = 0; i < faces.size(); ++i)
      if (faces[i] > 0) {
        _partOfSet[i] = static_cast<int>(parts.size());
        parts.push_back(_parts[i]);
      }
    if (parts.empty())
      parts.emplace_back();
    _parts = std::move(parts);
  }

  // The part each face is of; below 0 for a hole.
  std::vector<int> partsAt(double time, size_t faceCount) const {
    const auto called = [&](int set) {
      return _partOfSet.empty() ? set : _partOfSet[set];
    };
    std::vector<int> parts(faceCount, called(_rest));
    std::vector<bool> taken(_sets.empty() ? 0 : faceCount);
    for (size_t s = 0; s < _sets.size(); ++s) {
      auto set = _sets[s].second;
      const auto faces = set.getSchema().getValue(at(time)).getFaces();
      for (size_t i = 0; faces && i < faces->size(); ++i) {
        const int32_t face = (*faces)[i];
        if (face < 0 || static_cast<size_t>(face) >= faceCount || taken[face])
          continue;
        taken[face] = true;
        parts[face] = called(static_cast<int>(s));
      }
    }
    if constexpr (kIsCage) {
      const auto holes = _schema.getValue(at(time)).getHoles();
      for (size_t i = 0; holes && i < holes->size(); ++i)
        if (const int32_t face = (*holes)[i];
            face >= 0 && static_cast<size_t>(face) < faceCount)
          parts[face] = -1;
    }
    return parts;
  }

  mutable Schema _schema;
  PhAlembicFrame _frame;
  IV2fGeomParam _uvs;
  IN3fGeomParam _normals;
  Colors _colors;
  std::vector<std::pair<std::string, IFaceSet>> _sets;
  std::vector<int> _partOfSet; // the last, of those in none
  int _rest = 0;
};

// ── Curves ───────────────────────────────────────────────────────────────────

// As lines from point to point.
class CurvesShape : public PhAlembicShape {
public:
  CurvesShape(const ICurves &object, const PhAlembicFrame &frame)
      : PhAlembicShape(object.getName()), _schema(object.getSchema()),
        _frame(frame), _colors(_schema.getArbGeomParams()) {
    Times times;
    times.add(_schema.getPositionsProperty());
    _isWhole = times.add(_schema.getNumVerticesProperty());
    _colors.look([&](const auto &param) { _isWhole |= times.add(param); });
    _times = times.take();
    _isWhole &= !_times.empty();
  }

protected:
  Ph3dDecodeTopology topology() const override {
    return Ph3dDecodeTopology::Lines;
  }

  Layout layoutAt(const std::vector<double> &times) const override {
    Layout layout;
    Part &part = layout.parts.emplace_back();
    const auto sample = _schema.getValue(at(times.front()));
    const auto points = sample.getPositions();
    const auto counts = sample.getCurvesNumVertices();
    if (!points || !counts)
      return layout;
    const Colors::Sample colors = _colors.sample(times.front());
    const bool closes = sample.getWrap() == kPeriodic;
    // Only every third of a Bezier curve's points is on it.
    const uint32_t step =
        sample.getType() == kCubic && sample.getBasis() == kBezierBasis ? 3 : 1;
    uint32_t begin = 0;
    for (uint32_t curve = 0; curve < counts->size(); ++curve) {
      const int32_t count = (*counts)[curve];
      if (count < 0 || begin + static_cast<size_t>(count) > points->size())
        throw std::runtime_error("the curves of " + _name +
                                 " have more points than there are");
      const auto first = static_cast<uint32_t>(part.points.size());
      for (uint32_t i = 0; i < static_cast<uint32_t>(count); i += step) {
        const uint32_t point = begin + i;
        const auto vertex = static_cast<uint32_t>(part.points.size());
        part.points.push_back(point);
        part.colors.push_back(colors.of({point, point, curve}));
        if (i > 0)
          part.indices.insert(part.indices.end(), {vertex - 1, vertex});
      }
      const auto last = static_cast<uint32_t>(part.points.size());
      if (closes && last - first > 2)
        part.indices.insert(part.indices.end(), {last - 1, first});
      begin += static_cast<uint32_t>(count);
    }
    return layout;
  }

  Places placesAt(double time, const Layout &) const override {
    const auto points = _schema.getPositionsProperty().getValue(at(time));
    return {points ? placed(*points, _frame) : std::vector<PhVector3f>(), {}};
  }

private:
  ICurvesSchema _schema;
  PhAlembicFrame _frame;
  Colors _colors;
};

} // namespace

std::unique_ptr<PhAlembicShape>
PhAlembicShape::of(const IObject &object, const PhAlembicFrame &frame) {
  const auto &header = object.getHeader();
  if (IPolyMesh::matches(header))
    return std::make_unique<MeshShape<IPolyMeshSchema, false>>(
        IPolyMesh(object, kWrapExisting), frame);
  if (ISubD::matches(header))
    return std::make_unique<MeshShape<ISubDSchema, true>>(
        ISubD(object, kWrapExisting), frame);
  if (ICurves::matches(header))
    return std::make_unique<CurvesShape>(ICurves(object, kWrapExisting), frame);
  return nullptr;
}

std::shared_ptr<const PhAlembicShape::Layout> PhAlembicShape::layout() const {
  const std::lock_guard lock(_mutex);
  if (!_layout)
    _layout = std::make_shared<const Layout>(layoutAt(looksAt(_times)));
  return _layout;
}

Ph3dDecodeMesh PhAlembicShape::meshOf(size_t index, const Layout &layout,
                                      const Places &places) const {
  const Part &part = layout.parts.at(index);
  Ph3dDecodeMesh mesh;
  mesh.name = _name;
  mesh.topology = topology();
  mesh.indices = part.indices;
  mesh.vertices.resize(part.points.size());
  for (size_t i = 0; i < mesh.vertices.size(); ++i) {
    Ph3dDecodeVertex &vertex = mesh.vertices[i];
    vertex.position = places.points.at(part.points[i]);
    vertex.normal = part.normals.empty() ? PhVector3f(0.0f, 1.0f, 0.0f)
                                         : places.normals.at(part.normals[i]);
    vertex.color = part.colors[i];
    vertex.texCoord =
        part.texCoords.empty() ? PhVector2f(0.0f, 0.0f) : part.texCoords[i];
  }
  return mesh;
}

Ph3dDecodeMesh PhAlembicShape::mesh(size_t part) const {
  const double time = _times.empty() ? 0.0 : _times.front();
  // What it is then, and nothing to keep.
  if (_isWhole) {
    const Layout layout = layoutAt({time});
    return meshOf(part, layout, placesAt(time, layout));
  }
  const auto kept = layout();
  return meshOf(part, *kept, placesAt(time, *kept));
}

void PhAlembicShape::forget() const {
  const std::lock_guard lock(_mutex);
  _layout.reset();
}

void PhAlembicShape::moment(size_t index, size_t at,
                            Ph3dDecodeMoment &out) const {
  const double time = _times.at(at);
  if (_isWhole) {
    const Layout layout = layoutAt({time});
    out.mesh = meshOf(index, layout, placesAt(time, layout));
    return;
  }
  const auto kept = layout();
  const Part &part = kept->parts.at(index);
  const Places places = placesAt(time, *kept);
  out.positions.reserve(part.points.size());
  for (const uint32_t point : part.points)
    out.positions.push_back(places.points.at(point));
  out.normals.reserve(part.normals.size());
  for (const uint32_t slot : part.normals)
    out.normals.push_back(places.normals.at(slot));
}
