#include "core/PhMeshRows.hpp"

#include "core/PhMeshParts.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace PhMeshRows {

namespace {

using Eigen::Vector3f;
using PhMeshParts::Vertex;

Vertex vertexOf(const Points &points, size_t i) {
  Vertex vertex = PhMeshParts::vertexAt(
      points.at[i].toEigen(), i < points.normals.size()
                                  ? Vector3f(points.normals[i].toEigen())
                                  : Vector3f(Vector3f::Zero()));
  if (i < points.texCoords.size())
    vertex.texCoord = points.texCoords[i];
  if (i < points.colors.size())
    vertex.color = points.colors[i];
  return vertex;
}

std::vector<Vertex> verticesOf(const Points &points) {
  std::vector<Vertex> vertices;
  vertices.reserve(points.at.size());
  for (size_t i = 0; i < points.at.size(); ++i)
    vertices.push_back(vertexOf(points, i));
  return vertices;
}

// What each corner faces: the mean of the faces around its place, each by the
// angle it takes up there, so that it is the same whichever way a square is
// cut in two; but for those that bend away from its own. A vertex whose
// corners face apart becomes several.
void face(std::vector<Vertex> &vertices, std::vector<uint32_t> &indices,
          float creaseDegrees) {
  const auto places = PhMeshParts::pointsOf(vertices);
  const size_t count = indices.size() / 3;
  std::vector<Vector3f> way(count);
  std::vector<float> angle(indices.size());
  std::vector<Vector3f> sum(places.at.size(), Vector3f::Zero());
  std::vector<uint32_t> first(places.at.size() + 1, 0);
  for (size_t f = 0; f < count; ++f) {
    const auto at = [&](size_t corner) {
      return Vector3f(vertices[indices[f * 3 + corner % 3]].position.toEigen());
    };
    const Vector3f across = (at(1) - at(0)).cross(at(2) - at(0));
    const float length = across.norm();
    way[f] =
        length > 0.0f ? Vector3f(across / length) : Vector3f(Vector3f::Zero());
    for (size_t corner = 0; corner < 3; ++corner) {
      const Vector3f on = at(corner + 1) - at(corner);
      const Vector3f back = at(corner + 2) - at(corner);
      const size_t i = f * 3 + corner;
      angle[i] = std::atan2(length, on.dot(back));
      const uint32_t place = places.of[indices[i]];
      sum[place] += way[f] * angle[i];
      ++first[place + 1];
    }
  }
  const auto turned = [](const Vector3f &normal) {
    return PhVector3f(normal.squaredNorm() > 1e-30f
                          ? Vector3f(normal.normalized())
                          : Vector3f(Vector3f::UnitY()));
  };
  if (creaseDegrees >= 180.0f) {
    for (size_t v = 0; v < vertices.size(); ++v)
      vertices[v].normal = turned(sum[places.of[v]]);
    return;
  }

  // The corners at each place, one after another.
  for (size_t p = 0; p + 1 < first.size(); ++p)
    first[p + 1] += first[p];
  std::vector<uint32_t> around(indices.size());
  std::vector<uint32_t> next(first.begin(), first.end() - 1);
  for (size_t i = 0; i < indices.size(); ++i)
    around[next[places.of[indices[i]]]++] = static_cast<uint32_t>(i);
  const float least =
      std::cos(creaseDegrees * std::numbers::pi_v<float> / 180.0f) - 1e-5f;
  // A place where very many meet, as in the middle of a fan, is smooth: to ask
  // each of them about every other would take long.
  constexpr uint32_t kMostAround = 256;

  const size_t given = vertices.size();
  std::vector<bool> used(given, false);
  std::vector<uint32_t> other(given, PhMeshParts::kNone); // made of the same
  for (size_t i = 0; i < indices.size(); ++i) {
    const uint32_t vertex = indices[i];
    const uint32_t place = places.of[vertex];
    const uint32_t from = first[place], to = first[place + 1];
    Vector3f normal = sum[place];
    if (const Vector3f &own = way[i / 3];
        to - from <= kMostAround && own.squaredNorm() > 0.0f) {
      normal.setZero();
      for (uint32_t k = from; k < to; ++k)
        if (const Vector3f &with = way[around[k] / 3]; with.dot(own) >= least)
          normal += with * angle[around[k]];
    }
    const PhVector3f facing = turned(normal);
    if (!used[vertex]) {
      used[vertex] = true;
      vertices[vertex].normal = facing;
      continue;
    }
    uint32_t found = vertex;
    while (vertices[found].normal.dot(facing) < 0.9999f) {
      if (other[found] == PhMeshParts::kNone) {
        Vertex made = vertices[vertex];
        made.normal = facing;
        other[found] = static_cast<uint32_t>(vertices.size());
        vertices.push_back(made);
        other.push_back(PhMeshParts::kNone);
      }
      found = other[found];
    }
    indices[i] = found;
  }
}

Mesh meshOf(std::vector<Vertex> vertices, std::vector<uint32_t> indices,
            bool hasNormals, const Look &look) {
  if (indices.empty())
    return std::make_shared<PhMesh3d>();
  if (look.flip)
    for (size_t i = 0; i + 2 < indices.size(); i += 3)
      std::swap(indices[i + 1], indices[i + 2]);
  if (!hasNormals)
    face(vertices, indices, look.creaseDegrees);
  else if (look.flip)
    for (Vertex &vertex : vertices)
      vertex.normal = vertex.normal * -1.0f;
  return PhMeshParts::meshOf(
      vertices, indices, {{0, static_cast<uint32_t>(indices.size()), 0, 0}});
}

bool hasNormals(const Points &points) {
  return !points.at.empty() && points.normals.size() == points.at.size();
}

} // namespace

Mesh faces(const Points &points, std::span<const Face> faces, const Look &look,
           size_t *lost) {
  std::vector<uint32_t> indices;
  indices.reserve(faces.size() * 3);
  size_t without = 0;
  for (const Face &each : faces) {
    if (std::ranges::any_of(
            each, [&](uint32_t row) { return row >= points.at.size(); }))
      ++without;
    else
      indices.insert(indices.end(), each.begin(), each.end());
  }
  if (lost)
    *lost = without;
  return meshOf(verticesOf(points), std::move(indices), hasNormals(points),
                look);
}

Mesh grid(const Points &points, int across, bool closesAcross, bool closesDown,
          const Look &look) {
  const auto wide = static_cast<size_t>(std::max(across, 1));
  const size_t down = points.at.size() / wide;
  if (wide < 2 || down < 2)
    return std::make_shared<PhMesh3d>();
  // Where it closes the first come once more: a picture ends there, and does
  // not go all the way back between the last and the first.
  const size_t columns = wide + (closesAcross ? 1 : 0);
  const size_t rows = down + (closesDown ? 1 : 0);
  std::vector<Vertex> vertices;
  vertices.reserve(columns * rows);
  for (size_t j = 0; j < rows; ++j)
    for (size_t i = 0; i < columns; ++i) {
      const size_t row = (j % down) * wide + i % wide;
      Vertex vertex = vertexOf(points, row);
      if (points.texCoords.empty() || i == wide || j == down) {
        const PhVector2f laid(
            static_cast<float>(i) / static_cast<float>(columns - 1),
            static_cast<float>(j) / static_cast<float>(rows - 1));
        // Of ones that are given, on by as much as from the one before.
        if (points.texCoords.empty()) {
          vertex.texCoord = laid;
        } else {
          const size_t last = i == wide ? i - 1 : i;
          const size_t before = j == down ? j - 1 : j;
          PhVector2f on = points.texCoords[before * wide + last];
          if (i == wide)
            on = on + (on - points.texCoords[before * wide + last - 1]);
          if (j == down)
            on = on + (points.texCoords[before * wide + last] -
                       points.texCoords[(before - 1) * wide + last]);
          vertex.texCoord = on;
        }
      }
      vertices.push_back(vertex);
    }
  std::vector<uint32_t> indices;
  indices.reserve((columns - 1) * (rows - 1) * 6);
  for (size_t j = 0; j + 1 < rows; ++j)
    for (size_t i = 0; i + 1 < columns; ++i) {
      const auto a = static_cast<uint32_t>(j * columns + i);
      const auto b = static_cast<uint32_t>(a + columns);
      for (const uint32_t corner : {a, b, a + 1, a + 1, b, b + 1})
        indices.push_back(corner);
    }
  return meshOf(std::move(vertices), std::move(indices), hasNormals(points),
                look);
}

Mesh line(const Points &points, bool closes) {
  if (points.at.size() < 2)
    return std::make_shared<PhMesh3d>();
  std::vector<uint32_t> indices;
  const auto count = static_cast<uint32_t>(points.at.size());
  indices.reserve(count * 2);
  for (uint32_t i = 0; i + 1 < count; ++i) {
    indices.push_back(i);
    indices.push_back(i + 1);
  }
  if (closes && count > 2) {
    indices.push_back(count - 1);
    indices.push_back(0);
  }
  Mesh made =
      PhMeshParts::meshOf(verticesOf(points), indices,
                          {{0, static_cast<uint32_t>(indices.size()), 0, 0}});
  made->setTopology(PhMesh3d::Topology::Lines);
  return made;
}

Points pointsOf(const PhMesh3d &mesh, bool onePerPlace,
                std::vector<Face> *faces) {
  const auto given = mesh.vertices();
  std::vector<Vertex> vertices(given.begin(), given.end());
  std::vector<uint32_t> rowOf(vertices.size());
  if (onePerPlace) {
    const auto places = PhMeshParts::pointsOf(vertices);
    std::vector<Vertex> kept(places.at.size());
    std::vector<Vector3f> facing(places.at.size(), Vector3f::Zero());
    std::vector<bool> seen(places.at.size(), false);
    for (size_t v = 0; v < vertices.size(); ++v) {
      const uint32_t place = places.of[v];
      rowOf[v] = place;
      facing[place] += Vector3f(vertices[v].normal.toEigen());
      if (!seen[place])
        kept[place] = vertices[v];
      seen[place] = true;
    }
    for (size_t p = 0; p < kept.size(); ++p)
      if (facing[p].squaredNorm() > 1e-12f)
        kept[p].normal = PhVector3f(Vector3f(facing[p].normalized()));
    vertices = std::move(kept);
  } else {
    for (size_t v = 0; v < rowOf.size(); ++v)
      rowOf[v] = static_cast<uint32_t>(v);
  }

  Points points;
  for (const Vertex &vertex : vertices) {
    points.at.push_back(vertex.position);
    points.normals.push_back(vertex.normal);
    points.texCoords.push_back(vertex.texCoord);
    points.colors.push_back(vertex.color);
  }
  if (faces) {
    faces->clear();
    if (mesh.topology() == PhMesh3d::Topology::Triangles) {
      // Its own numbers of vertices, whatever ranges it is drawn in.
      const auto soup = PhMeshParts::soupOf(mesh);
      for (size_t i = 0; i + 2 < soup.indices.size(); i += 3) {
        const Face each{rowOf[soup.indices[i]], rowOf[soup.indices[i + 1]],
                        rowOf[soup.indices[i + 2]]};
        if (!onePerPlace ||
            (each[0] != each[1] && each[1] != each[2] && each[2] != each[0]))
          faces->push_back(each);
      }
    }
  }
  return points;
}

} // namespace PhMeshRows
