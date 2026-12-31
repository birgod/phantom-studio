#include "core/PhMeshParts.hpp"

#include "core/PhByteArray.hpp"

#include <cmath>
#include <numeric>
#include <unordered_map>

#include <Eigen/Geometry>
#include <tesselator.h>

namespace PhMeshParts {

using Eigen::Vector3f;

namespace {
void setVertices(PhMesh3d &mesh, const std::vector<Vertex> &vertices) {
  mesh.setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(Vertex)),
      static_cast<uint32_t>(vertices.size()));
}

} // namespace

Soup soupOf(const PhMesh3d &mesh) {
  Soup out;
  const auto held = mesh.vertices();
  out.vertices.assign(held.begin(), held.end());
  std::vector<uint32_t> all;
  if (mesh.indexCount() > 0) {
    const auto *data =
        reinterpret_cast<const uint32_t *>(mesh.indexData().data());
    all.assign(data, data + mesh.indexCount());
  } else {
    all.resize(held.size());
    std::iota(all.begin(), all.end(), 0u);
  }
  auto subMeshes = mesh.subMeshes();
  if (subMeshes.empty())
    subMeshes.push_back({0, static_cast<uint32_t>(all.size()), 0, 0});
  out.indices.reserve(all.size());
  for (const auto &sub : subMeshes) {
    const size_t end =
        std::min<size_t>(size_t(sub.firstIndex) + sub.indexCount, all.size());
    const auto first = static_cast<uint32_t>(out.indices.size());
    for (size_t i = sub.firstIndex; i + 2 < end; i += 3) {
      std::array<uint32_t, 3> corner;
      bool valid = true;
      for (size_t k = 0; k < 3; ++k) {
        corner[k] = all[i + k] + static_cast<uint32_t>(sub.vertexOffset);
        valid = valid && corner[k] < held.size();
      }
      if (valid)
        out.indices.insert(out.indices.end(), corner.begin(), corner.end());
    }
    out.ranges.push_back({first,
                          static_cast<uint32_t>(out.indices.size()) - first, 0,
                          sub.materialSlotIndex});
  }
  return out;
}

Mesh meshOf(const std::vector<Vertex> &vertices,
            const std::vector<uint32_t> &indices,
            const std::vector<PhMesh3d::PhSubMesh3d> &ranges) {
  auto mesh = std::make_shared<PhMesh3d>();
  setVertices(*mesh, vertices);
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  for (const auto &range : ranges)
    mesh->addSubMesh(range);
  return mesh;
}

Mesh withVertices(const PhMesh3d &mesh, const std::vector<Vertex> &vertices) {
  auto out = std::make_shared<PhMesh3d>();
  out->setTopology(mesh.topology());
  setVertices(*out, vertices);
  if (mesh.indexCount() > 0)
    out->setIndexData(mesh.indexData(), mesh.indexCount());
  for (const auto &sub : mesh.subMeshes())
    out->addSubMesh(sub);
  return out;
}

Points pointsOf(const std::vector<Vertex> &vertices) {
  Points out;
  out.of.assign(vertices.size(), kNone);
  if (vertices.empty())
    return out;
  Vector3f low = vertices.front().position.toEigen(), high = low;
  for (const Vertex &vertex : vertices) {
    low = low.cwiseMin(vertex.position.toEigen());
    high = high.cwiseMax(vertex.position.toEigen());
  }
  const float near = std::max((high - low).norm() * 1e-5f, 1e-12f);
  // Cells of many times that, so that hardly a point is near another cell; set
  // off a little, since many a point is at a round number.
  const float cell = near * 16.0f;
  low -= Vector3f::Constant(cell * 0.37f);
  const auto keyOf = [](const std::array<int64_t, 3> &at) {
    return mixed(uint64_t(at[0]) * 0x9e3779b97f4a7c15ull ^
                 mixed(uint64_t(at[1]) * 0xd6e8feb86659fd93ull ^
                       mixed(uint64_t(at[2]))));
  };
  std::unordered_map<uint64_t, uint32_t> first; // by cell
  first.reserve(vertices.size());
  std::vector<uint32_t> next; // in the same cell, by point
  for (size_t v = 0; v < vertices.size(); ++v) {
    const Vector3f position = vertices[v].position.toEigen();
    std::array<int64_t, 3> middle;
    std::array<int, 3> beside{0, 0, 0};
    for (int axis = 0; axis < 3; ++axis) {
      const double place = double(position[axis] - low[axis]) / cell;
      middle[axis] = std::isfinite(place) ? int64_t(std::floor(place)) : 0;
      const double within = place - std::floor(place);
      if (within < 1.0 / 16.0)
        beside[axis] = -1;
      else if (within > 15.0 / 16.0)
        beside[axis] = 1;
    }
    uint32_t found = kNone;
    for (int corner = 0; corner < 8 && found == kNone; ++corner) {
      std::array<int64_t, 3> at = middle;
      bool other = true;
      for (int axis = 0; axis < 3; ++axis)
        if (corner & (1 << axis)) {
          other = other && beside[axis] != 0;
          at[axis] += beside[axis];
        }
      if (!other)
        continue;
      const auto cellOf = first.find(keyOf(at));
      if (cellOf == first.end())
        continue;
      for (uint32_t p = cellOf->second; p != kNone; p = next[p])
        if ((out.at[p] - position).squaredNorm() <= near * near) {
          found = p;
          break;
        }
    }
    if (found == kNone) {
      found = static_cast<uint32_t>(out.at.size());
      out.at.push_back(position);
      const auto [held, added] = first.try_emplace(keyOf(middle), found);
      next.push_back(added ? kNone : held->second);
      held->second = found;
    }
    out.of[v] = found;
  }
  return out;
}

float windingOf(const Soup &soup) {
  float agreement = 0.0f;
  for (size_t i = 0; i + 2 < soup.indices.size(); i += 3) {
    const Vertex &a = soup.vertices[soup.indices[i]],
                 &b = soup.vertices[soup.indices[i + 1]],
                 &c = soup.vertices[soup.indices[i + 2]];
    const Vector3f pa = a.position.toEigen();
    const Vector3f cross =
        (b.position.toEigen() - pa).cross(c.position.toEigen() - pa);
    agreement +=
        cross.dot(a.normal.toEigen() + b.normal.toEigen() + c.normal.toEigen());
  }
  return agreement < 0.0f ? -1.0f : 1.0f;
}

Edges edgesOf(const std::vector<uint32_t> &indices,
              const std::vector<uint32_t> &pointOf) {
  Edges out;
  out.from.resize(indices.size());
  Pairs held(indices.size() / 2 + 16);
  for (size_t i = 0; i + 2 < indices.size(); i += 3)
    for (size_t k = 0; k < 3; ++k) {
      const uint32_t a = pointOf[indices[i + k]],
                     b = pointOf[indices[i + (k + 1) % 3]],
                     c = pointOf[indices[i + (k + 2) % 3]];
      bool added = false;
      uint32_t &number = held.at(a, b, added);
      if (added) {
        number = static_cast<uint32_t>(out.all.size());
        out.all.push_back({.a = a, .b = b});
      }
      out.from[i + k] = number;
      Edge &edge = out.all[number];
      if (edge.faces < 2) {
        edge.across[edge.faces] = c;
        edge.corners[edge.faces] = static_cast<uint32_t>(i + k);
      }
      ++edge.faces;
    }
  return out;
}

Grid::Grid(const Vector3f &from, const Vector3f &high, float cell)
    : low(from), cell(cell) {
  size = ((high - low) / cell).array().ceil().cast<int>() + 2;
  field.assign(size_t(size.x()) * size.y() * size.z(), 0.0f);
}

Vector3f Grid::rise(const Vector3f &place) const {
  const Vector3f within = (place - low) / cell;
  const auto read = [&](const Vector3f &to) {
    std::array<int, 3> from;
    std::array<float, 3> share;
    for (int axis = 0; axis < 3; ++axis) {
      const float held = std::clamp(to[axis], 0.0f, float(size[axis]) - 1.001f);
      from[axis] = static_cast<int>(held);
      share[axis] = held - float(from[axis]);
    }
    float sum = 0.0f;
    for (int c = 0; c < 8; ++c) {
      const int dx = c & 1, dy = c >> 1 & 1, dz = c >> 2;
      sum += field[at(from[0] + dx, from[1] + dy, from[2] + dz)] *
             (dx ? share[0] : 1.0f - share[0]) *
             (dy ? share[1] : 1.0f - share[1]) *
             (dz ? share[2] : 1.0f - share[2]);
    }
    return sum;
  };
  Vector3f out;
  for (int axis = 0; axis < 3; ++axis) {
    Vector3f step = Vector3f::Zero();
    step[axis] = 0.75f;
    out[axis] = read(within + step) - read(within - step);
  }
  return out;
}

bool Grid::crosses(int x, int y, int z, Vector3f &place) const {
  std::array<float, 8> corner;
  int within = 0;
  for (int c = 0; c < 8; ++c) {
    corner[c] = field[at(x + (c & 1), y + (c >> 1 & 1), z + (c >> 2))];
    within += corner[c] >= 0.0f ? 1 : 0;
  }
  if (within == 0 || within == 8)
    return false;
  Vector3f sum = Vector3f::Zero();
  int crossings = 0;
  for (int c = 0; c < 8; ++c)
    for (int axis = 0; axis < 3; ++axis) {
      const int other = c | (1 << axis);
      if (other == c || (corner[c] >= 0.0f) == (corner[other] >= 0.0f))
        continue;
      Vector3f there(float(c & 1), float(c >> 1 & 1), float(c >> 2));
      there[axis] = corner[c] / (corner[c] - corner[other]);
      sum += there;
      ++crossings;
    }
  place =
      low +
      (Vector3f(float(x), float(y), float(z)) + sum / float(crossings)) * cell;
  return true;
}

Mesh Grid::joined(const std::vector<uint32_t> &vertexOf,
                  const std::vector<Vertex> &vertices) const {
  std::vector<uint32_t> indices;
  for (int z = 1; z + 1 < size.z(); ++z)
    for (int y = 1; y + 1 < size.y(); ++y)
      for (int x = 1; x + 1 < size.x(); ++x) {
        const bool inside = field[at(x, y, z)] >= 0.0f;
        for (int axis = 0; axis < 3; ++axis) {
          Eigen::Vector3i step = Eigen::Vector3i::Zero();
          step[axis] = 1;
          if (inside ==
              (field[at(x + step.x(), y + step.y(), z + step.z())] >= 0.0f))
            continue;
          // The four cells around the edge, in order around it.
          Eigen::Vector3i u = Eigen::Vector3i::Zero(),
                          v = Eigen::Vector3i::Zero();
          u[(axis + 1) % 3] = 1;
          v[(axis + 2) % 3] = 1;
          const auto cellAt = [&](const Eigen::Vector3i &back) {
            return vertexOf[at(x - back.x(), y - back.y(), z - back.z())];
          };
          const uint32_t a = cellAt(u + v), b = cellAt(v),
                         c = cellAt(Eigen::Vector3i::Zero()), d = cellAt(u);
          if (a == kNone || b == kNone || c == kNone || d == kNone)
            continue;
          if (inside)
            indices.insert(indices.end(), {a, b, c, a, c, d});
          else
            indices.insert(indices.end(), {a, c, b, a, d, c});
        }
      }
  if (indices.empty())
    return std::make_shared<PhMesh3d>();
  return meshOf(vertices, indices,
                {{0, static_cast<uint32_t>(indices.size()), 0, 0}});
}

Vertex vertexAt(const Vector3f &place, const Vector3f &normal) {
  return {PhVector3f(place),
          PhVector3f(normal.squaredNorm() > 1e-20f
                         ? Vector3f(normal.normalized())
                         : Vector3f(Vector3f::UnitY())),
          PhColor(1.0f, 1.0f, 1.0f, 1.0f), PhVector2f(place.x(), -place.y())};
}

void dropEmpty(Soup &soup, const Points &points) {
  std::vector<uint32_t> indices;
  indices.reserve(soup.indices.size());
  for (auto &range : soup.ranges) {
    const auto first = static_cast<uint32_t>(indices.size());
    for (uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount;
         i += 3) {
      const uint32_t a = soup.indices[i], b = soup.indices[i + 1],
                     c = soup.indices[i + 2];
      if (points.of[a] != points.of[b] && points.of[b] != points.of[c] &&
          points.of[c] != points.of[a])
        indices.insert(indices.end(), {a, b, c});
    }
    range.firstIndex = first;
    range.indexCount = static_cast<uint32_t>(indices.size()) - first;
  }
  soup.indices = std::move(indices);
}

std::vector<std::vector<uint32_t>> ringsOf(const std::vector<Segment> &segments,
                                           int &left) {
  std::unordered_map<uint32_t, std::vector<uint32_t>> to;
  for (const auto &[a, b] : segments)
    to[a].push_back(b);
  std::vector<std::vector<uint32_t>> rings;
  for (const auto &[start, unused] : segments) {
    while (!to[start].empty()) {
      std::vector<uint32_t> path{start};
      std::unordered_map<uint32_t, size_t> place{{start, 0}};
      for (;;) {
        auto &next = to[path.back()];
        if (next.empty()) {
          ++left;
          break;
        }
        const uint32_t here = next.back();
        next.pop_back();
        const auto [seen, isNew] = place.try_emplace(here, path.size());
        if (isNew) {
          path.push_back(here);
          continue;
        }
        const size_t from = seen->second;
        if (path.size() - from > 2)
          rings.emplace_back(path.begin() + static_cast<ptrdiff_t>(from),
                             path.end());
        for (size_t i = from + 1; i < path.size(); ++i)
          place.erase(path[i]);
        path.resize(from + 1);
        if (from == 0)
          break;
      }
    }
  }
  return rings;
}

std::vector<uint32_t> filled(const std::vector<std::vector<uint32_t>> &rings,
                             std::vector<Vector3f> &at,
                             const Vector3f &normal) {
  std::vector<uint32_t> out;
  TESStesselator *tess = tessNewTess(nullptr);
  if (!tess)
    return out;
  // Rather than slivers between points in one line.
  tessSetOption(tess, TESS_CONSTRAINED_DELAUNAY_TRIANGULATION, 1);
  std::vector<uint32_t> given;
  // As the library was built, which it cannot tell of what it is given.
  std::vector<TESSreal> numbers;
  for (const auto &ring : rings) {
    numbers.clear();
    for (const uint32_t point : ring) {
      given.push_back(point);
      numbers.insert(numbers.end(), at[point].data(), at[point].data() + 3);
    }
    tessAddContour(tess, 3, numbers.data(), sizeof(TESSreal) * 3,
                   static_cast<int>(ring.size()));
  }
  const TESSreal way[3] = {normal.x(), normal.y(), normal.z()};
  if (tessTesselate(tess, TESS_WINDING_NONZERO, TESS_POLYGONS, 3, 3, way)) {
    const TESSreal *vertices = tessGetVertices(tess);
    const TESSindex *numbersOf = tessGetVertexIndices(tess);
    const int vertexCount = tessGetVertexCount(tess);
    std::vector<uint32_t> pointOf;
    for (int i = 0; i < vertexCount; ++i) {
      if (numbersOf[i] != TESS_UNDEF) {
        pointOf.push_back(given[static_cast<size_t>(numbersOf[i])]);
        continue;
      }
      pointOf.push_back(static_cast<uint32_t>(at.size()));
      at.emplace_back(static_cast<float>(vertices[i * 3]),
                      static_cast<float>(vertices[i * 3 + 1]),
                      static_cast<float>(vertices[i * 3 + 2]));
    }
    const TESSindex *triangles = tessGetElements(tess);
    for (int i = 0; i < tessGetElementCount(tess) * 3; i += 3) {
      if (triangles[i] == TESS_UNDEF || triangles[i + 1] == TESS_UNDEF ||
          triangles[i + 2] == TESS_UNDEF)
        continue;
      for (int k = 0; k < 3; ++k)
        out.push_back(pointOf[static_cast<size_t>(triangles[i + k])]);
    }
  }
  tessDeleteTess(tess);
  return out;
}

// Ericson, Real-Time Collision Detection, 5.1.5.
Nearest nearestOn(const Vector3f &a, const Vector3f &b, const Vector3f &c,
                  const Vector3f &p) {
  const auto made = [&](float v, float w) {
    return Nearest{(a + (b - a) * v + (c - a) * w - p).squaredNorm(),
                   {1.0f - v - w, v, w}};
  };
  const Vector3f ab = b - a, ac = c - a, ap = p - a;
  const float d1 = ab.dot(ap), d2 = ac.dot(ap);
  if (d1 <= 0.0f && d2 <= 0.0f)
    return made(0.0f, 0.0f);
  const Vector3f bp = p - b;
  const float d3 = ab.dot(bp), d4 = ac.dot(bp);
  if (d3 >= 0.0f && d4 <= d3)
    return made(1.0f, 0.0f);
  const float vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f)
    return made(d1 / std::max(d1 - d3, 1e-30f), 0.0f);
  const Vector3f cp = p - c;
  const float d5 = ab.dot(cp), d6 = ac.dot(cp);
  if (d6 >= 0.0f && d5 <= d6)
    return made(0.0f, 1.0f);
  const float vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f)
    return made(0.0f, d2 / std::max(d2 - d6, 1e-30f));
  const float va = d3 * d6 - d5 * d4;
  if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) {
    const float w = (d4 - d3) / std::max((d4 - d3) + (d5 - d6), 1e-30f);
    return made(1.0f - w, w);
  }
  const float whole = 1.0f / std::max(va + vb + vc, 1e-30f);
  return made(vb * whole, vc * whole);
}

} // namespace PhMeshParts
