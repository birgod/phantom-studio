#include "scene/3d/components/PhMeshTableComponents3d.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhMeshRows.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhTableResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr size_t kMostRows = 1'000'000; // that a table holds

const std::array<std::string, 12> kPointColumns = {
    "x", "y", "z", "nx", "ny", "nz", "u", "v", "r", "g", "b", "a"};
const std::array<std::string, 4> kFaceColumns = {"a", "b", "c", "d"};

uint64_t changesOf(const PhRef<PhTableResource> &table) {
  const auto shared = table.shared();
  return shared ? shared->changes() : 0;
}

PhMeshRows::Points readPoints(const PhTableResource &table) {
  const auto columns = table.numbersOf(kPointColumns);
  PhMeshRows::Points points;
  size_t count = 0;
  for (size_t c = 0; c < 3; ++c)
    count = std::max(count, columns[c].size());
  // Of a column there is none of, what it is without.
  const auto number = [&](size_t column, size_t row, float otherwise) {
    if (row >= columns[column].size())
      return otherwise;
    const auto read = static_cast<float>(columns[column][row]);
    return std::isfinite(read) ? read : 0.0f; // one too large for a mesh
  };
  const auto has = [&](size_t column) { return !columns[column].empty(); };
  points.at.reserve(count);
  for (size_t i = 0; i < count; ++i)
    points.at.push_back(
        {number(0, i, 0.0f), number(1, i, 0.0f), number(2, i, 0.0f)});
  if (has(3) && has(4) && has(5))
    for (size_t i = 0; i < count; ++i)
      points.normals.push_back(
          {number(3, i, 0.0f), number(4, i, 0.0f), number(5, i, 0.0f)});
  if (has(6) || has(7))
    for (size_t i = 0; i < count; ++i)
      points.texCoords.push_back({number(6, i, 0.0f), number(7, i, 0.0f)});
  if (has(8) || has(9) || has(10) || has(11))
    for (size_t i = 0; i < count; ++i)
      points.colors.push_back(PhColor(number(8, i, 1.0f), number(9, i, 1.0f),
                                      number(10, i, 1.0f),
                                      number(11, i, 1.0f)));
  return points;
}

// A face of four is two; one with a corner that is no row is one that is lost.
std::vector<PhMeshRows::Face> readFaces(const PhTableResource &table) {
  constexpr uint32_t kNoRow = std::numeric_limits<uint32_t>::max();
  const auto columns = table.numbersOf(kFaceColumns, -1.0);
  const auto row = [&](size_t column, size_t face) {
    const double number =
        face < columns[column].size() ? columns[column][face] : -1.0;
    return number >= 0.0 && number < static_cast<double>(kMostRows)
               ? static_cast<uint32_t>(std::lround(number))
               : kNoRow;
  };
  std::vector<PhMeshRows::Face> faces;
  for (size_t f = 0; f < columns[0].size(); ++f) {
    const PhMeshRows::Face face{row(0, f), row(1, f), row(2, f)};
    faces.push_back(face);
    if (const uint32_t fourth = row(3, f); fourth != kNoRow)
      faces.push_back({face[0], face[2], fourth});
  }
  return faces;
}

} // namespace

// ── Table Mesh ───────────────────────────────────────────────────────────────

PhTableMeshComponent3d::PhTableMeshComponent3d() = default;
PhTableMeshComponent3d::~PhTableMeshComponent3d() = default;

PhRef<PhTableResource> PhTableMeshComponent3d::points() const {
  return _points;
}
void PhTableMeshComponent3d::setPoints(PhRef<PhTableResource> table) {
  if (_points.get() == table.get())
    return;
  _points = std::move(table);
  _chosen = true;
  notifyPropertyChanged("points");
}
PhRef<PhTableResource> PhTableMeshComponent3d::faces() const { return _faces; }
void PhTableMeshComponent3d::setFaces(PhRef<PhTableResource> table) {
  if (_faces.get() == table.get())
    return;
  _faces = std::move(table);
  _chosen = true;
  notifyPropertyChanged("faces");
}
void PhTableMeshComponent3d::setJoin(PhTableMeshJoin join) {
  if (_join == join)
    return;
  change(_join, join, "join");
  notifyPropertyChanged("isGrid");
  notifyPropertyChanged("canClose");
}
void PhTableMeshComponent3d::setAcross(int points) {
  change(_across, std::max(points, 2), "across");
}
void PhTableMeshComponent3d::setCrease(float degrees) {
  change(_crease, std::clamp(degrees, 0.0f, 180.0f), "crease");
}

bool PhTableMeshComponent3d::hasLiveContent() const {
  const auto points = _points.shared(), faces = _faces.shared();
  return (points && points->isLive()) || (faces && faces->isLive());
}

bool PhTableMeshComponent3d::lookAround() {
  const uint64_t points = changesOf(_points), faces = changesOf(_faces);
  const bool other = std::exchange(_chosen, false) || points != _seenPoints ||
                     faces != _seenFaces;
  _seenPoints = points;
  _seenFaces = faces;
  return other;
}

PhMeshModifierComponent3d::Mesh PhTableMeshComponent3d::modify(const Mesh &) {
  const auto table = _points.shared();
  if (!table) {
    report(PhDiagnostic::info("Choose a Table with columns x, y and z."));
    return nullptr;
  }
  const PhMeshRows::Points points = readPoints(*table);
  if (points.at.empty()) {
    report(table->rowCount() > 0
               ? PhDiagnostic::error("The table has no column x, y or z.")
               : PhDiagnostic::info("The table has no rows."));
    return nullptr;
  }
  const PhMeshRows::Look look{_crease, _flips};
  const auto from = _faces.shared();
  Mesh made;
  size_t lost = 0;
  if (from || _join == PhTableMeshJoin::Triangles) {
    std::vector<PhMeshRows::Face> faces;
    if (from)
      faces = readFaces(*from);
    else
      for (uint32_t i = 0; i + 2 < points.at.size(); i += 3)
        faces.push_back({i, i + 1, i + 2});
    made = PhMeshRows::faces(points, faces, look, &lost);
    if (!made->isValid()) {
      report(PhDiagnostic::warning(
          from ? "No face has its corners in the table of points: a, b and c "
                 "are numbers of rows, from 0."
               : "A triangle takes three rows."));
      return made;
    }
  } else if (_join == PhTableMeshJoin::Grid) {
    made = PhMeshRows::grid(points, _across, _closesAcross, _closesDown, look);
    if (!made->isValid()) {
      report(PhDiagnostic::warning(std::format(
          "{} points are not two rows of {}.", points.at.size(), _across)));
      return made;
    }
  } else {
    made = PhMeshRows::line(points, _closesAcross);
    report(made->isValid() ? PhDiagnostic::ok(std::format(
                                 "{} lines.", made->indexCount() / 2))
                           : PhDiagnostic::warning("A line takes two points."));
    return made;
  }
  const size_t triangles = made->indexCount() / 3;
  report(lost > 0
             ? PhDiagnostic::warning(std::format(
                   "{} triangles. {} have a corner in no row of the points.",
                   triangles, lost))
             : PhDiagnostic::ok(std::format("{} triangles.", triangles)));
  return made;
}

// ── Write to Table ───────────────────────────────────────────────────────────

PhMeshToTableComponent3d::PhMeshToTableComponent3d() = default;
PhMeshToTableComponent3d::~PhMeshToTableComponent3d() = default;

PhRef<PhTableResource> PhMeshToTableComponent3d::points() const {
  return _points;
}
void PhMeshToTableComponent3d::setPoints(PhRef<PhTableResource> table) {
  if (_points.get() == table.get())
    return;
  _points = std::move(table);
  _chosen = true;
  notifyPropertyChanged("points");
}
PhRef<PhTableResource> PhMeshToTableComponent3d::faces() const {
  return _faces;
}
void PhMeshToTableComponent3d::setFaces(PhRef<PhTableResource> table) {
  if (_faces.get() == table.get())
    return;
  _faces = std::move(table);
  _chosen = true;
  notifyPropertyChanged("faces");
}

// What it wrote is gone when the last scene stopped, or it was reset.
bool PhMeshToTableComponent3d::lookAround() {
  const auto isGone = [](const PhRef<PhTableResource> &table) {
    const auto held = table.shared();
    return held && !held->isWritten();
  };
  return std::exchange(_chosen, false) || isGone(_points) || isGone(_faces);
}

PhMeshModifierComponent3d::Mesh
PhMeshToTableComponent3d::modify(const Mesh &mesh) {
  const auto into = _points.shared(), facesInto = _faces.shared();
  const auto done = [&](PhDiagnostic diagnostic) {
    report(std::move(diagnostic));
    return mesh;
  };
  if (!into && !facesInto)
    return done(PhDiagnostic::info("Choose a Table to write to."));
  if (into == facesInto)
    return done(PhDiagnostic::error(
        "Points and faces are different rows: they need a table each."));
  // It would be another mesh for what was written of it, over and over.
  for (const auto *reads : node()->getComponents<PhTableMeshComponent3d>())
    for (const auto &from : {reads->points().shared(), reads->faces().shared()})
      if (reads->isEnabled() && from && (from == into || from == facesInto))
        return done(PhDiagnostic::error(
            "This mesh is made of that table. Choose another."));

  std::vector<PhMeshRows::Face> faces;
  const PhMeshRows::Points points =
      PhMeshRows::pointsOf(*mesh, _onePerPlace, facesInto ? &faces : nullptr);
  const size_t count = points.at.size();
  if (count > kMostRows || faces.size() > kMostRows)
    return done(PhDiagnostic::error(std::format(
        "The mesh has {} points and {} faces, and a table no more than {} "
        "rows. Decimate it before.",
        count, faces.size(), kMostRows)));

  using Column = std::pair<std::string, std::vector<double>>;
  if (into) {
    std::vector<Column> columns;
    const auto add = [&](size_t name, const auto &number) {
      std::vector<double> numbers(count);
      for (size_t i = 0; i < count; ++i)
        numbers[i] = static_cast<double>(number(i));
      columns.emplace_back(kPointColumns[name], std::move(numbers));
    };
    for (int k = 0; k < 3; ++k)
      add(static_cast<size_t>(k), [&](size_t i) { return points.at[i][k]; });
    if (_details) {
      for (int k = 0; k < 3; ++k)
        add(static_cast<size_t>(3 + k),
            [&](size_t i) { return points.normals[i][k]; });
      for (int k = 0; k < 2; ++k)
        add(static_cast<size_t>(6 + k),
            [&](size_t i) { return points.texCoords[i][k]; });
      add(8, [&](size_t i) { return points.colors[i].r; });
      add(9, [&](size_t i) { return points.colors[i].g; });
      add(10, [&](size_t i) { return points.colors[i].b; });
      add(11, [&](size_t i) { return points.colors[i].a; });
    }
    into->setAll(columns);
  }
  if (facesInto) {
    std::vector<Column> columns;
    for (size_t k = 0; k < 3; ++k) {
      std::vector<double> rows(faces.size());
      for (size_t f = 0; f < faces.size(); ++f)
        rows[f] = static_cast<double>(faces[f][k]);
      columns.emplace_back(kFaceColumns[k], std::move(rows));
    }
    facesInto->setAll(columns);
  }
  return done(PhDiagnostic::ok(
      facesInto ? std::format("{} points, {} faces.", count, faces.size())
                : std::format("{} points.", count)));
}

PH_REGISTRATION {
  PhEnum<PhTableMeshJoin>("TableMeshJoin")
      .module("Scene3d")
      .value("Triangles", PhTableMeshJoin::Triangles)
      .value("Grid", PhTableMeshJoin::Grid)
      .value("Line", PhTableMeshJoin::Line);

  using From = PhTableMeshComponent3d;
  PhType<From>("TableMeshComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Table Mesh")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::CompanionComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Label, "Table Mesh")
      .typeMeta(PhMeta::Description,
                "A mesh whose points are the rows of a Table, which a graph, a "
                "script or a sound can write while it plays.")
      .property("points", &From::points, &From::setPoints)
      .meta(PhMeta::Description,
            "Columns x, y and z, in metres. If there are such, nx, ny and nz "
            "are the way it faces, u and v where a picture lies, and r, g, b "
            "and a its colour from 0 to 1.")
      .property("faces", &From::faces, &From::setFaces)
      .meta(PhMeta::Description,
            "Columns a, b and c, and d for faces of four: which rows of the "
            "points the corners are, from 0. Without it, Join says how they "
            "are joined.")
      .property("join", &From::join, &From::setJoin)
      .meta(PhMeta::Description,
            "Every three rows a triangle, all of them a grid, or a line from "
            "each to the next.")
      .readOnlyProperty("isGrid", &From::isGrid)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("canClose", &From::canClose)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("across", &From::across, &From::setAcross)
      .meta(PhMeta::Min, 2)
      .meta(PhMeta::EditorVisibleWhen, "isGrid")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description,
            "How many points there are to a row of the grid. The next row "
            "begins with the one after them.")
      .property("closeAcross", &From::closesAcross, &From::setClosesAcross)
      .meta(PhMeta::EditorVisibleWhen, "canClose")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description,
            "The last point of a row, or of the line, is joined to its first.")
      .property("closeDown", &From::closesDown, &From::setClosesDown)
      .meta(PhMeta::EditorVisibleWhen, "isGrid")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description, "The last row is joined to the first.")
      .property("crease", &From::crease, &From::setCrease)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Unit, "°")
      .meta(PhMeta::Description,
            "Edges that bend more than this are sharp. It says nothing for "
            "points with nx, ny and nz.")
      .property("flip", &From::flips, &From::setFlips)
      .meta(PhMeta::Description, "It faces the other way.");

  using To = PhMeshToTableComponent3d;
  PhType<To>("MeshToTableComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Write to Table")
      .typeMeta(PhMeta::Description,
                "The points of the mesh, as those before this made it, into a "
                "Table for a graph or a script to read. All that was in there "
                "is written over whenever the mesh changes. A graph can move "
                "the points for a Table Mesh on another node to draw.")
      .property("points", &To::points, &To::setPoints)
      .meta(PhMeta::Description,
            "A row for each point: x, y and z in metres from the node.")
      .property("faces", &To::faces, &To::setFaces)
      .meta(PhMeta::Description,
            "Another table, with a row for each triangle: a, b and c are the "
            "rows of the points its corners are.")
      .property("onePerPlace", &To::onePerPlace, &To::setOnePerPlace)
      .meta(PhMeta::Description,
            "One row for each place. Off, there are several where the mesh "
            "has a hard edge or a seam, as it is drawn.")
      .property("details", &To::details, &To::setDetails)
      .meta(PhMeta::Description,
            "The way it faces, where a picture lies and its colour as well: "
            "nx, ny, nz, u, v, r, g, b and a.");
}
