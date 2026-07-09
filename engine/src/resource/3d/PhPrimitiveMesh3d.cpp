#include "PhPrimitiveMesh3d.hpp"
#include "PhMesh3dResource.hpp"
#include <cmath>
#include <numbers>
#include <vector>

namespace PhPrimitiveMesh3d {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

using Vertex = PhMesh3d::Vertex;

Vertex makeVertex(float px, float py, float pz, float nx, float ny, float nz,
                  float u, float v) {
  Vertex vertex;
  vertex.position = {px, py, pz};
  vertex.normal = {nx, ny, nz};
  vertex.color = {1.0f, 1.0f, 1.0f, 1.0f};
  vertex.texCoord = {u, v};
  return vertex;
}

std::shared_ptr<PhMesh3dResource>
makeMesh(const std::vector<Vertex> &vertices,
         const std::vector<uint32_t> &indices) {
  auto mesh = std::make_shared<PhMesh3d>();

  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));

  PhMesh3d::PhSubMesh3d sub;
  sub.firstIndex = 0;
  sub.indexCount = static_cast<uint32_t>(indices.size());
  sub.vertexOffset = 0;
  sub.materialSlotIndex = 0;
  mesh->addSubMesh(sub);

  auto resource = std::make_shared<PhMesh3dResource>();
  resource->setMesh(std::move(mesh));
  return resource;
}

// Cap disc in the XZ plane at the given height, facing ny (+1 or -1).
void appendCap(std::vector<Vertex> &vertices, std::vector<uint32_t> &indices,
               float radius, float y, float ny, int segments) {
  const auto center = static_cast<uint32_t>(vertices.size());
  vertices.push_back(makeVertex(0, y, 0, 0, ny, 0, 0.5f, 0.5f));
  for (int i = 0; i <= segments; ++i) {
    float a = i * 2.0f * kPi / segments;
    float c = std::cos(a), s = std::sin(a);
    vertices.push_back(makeVertex(c * radius, y, s * radius, 0, ny, 0,
                                  c * 0.5f + 0.5f, s * 0.5f + 0.5f));
  }
  for (int i = 0; i < segments; ++i) {
    uint32_t i0 = center + 1 + i;
    uint32_t i1 = center + 1 + i + 1;
    if (ny > 0)
      indices.insert(indices.end(), {center, i1, i0});
    else
      indices.insert(indices.end(), {center, i0, i1});
  }
}

} // namespace

std::shared_ptr<PhMesh3dResource> createBox(float width, float height,
                                            float depth) {
  const float x = width * 0.5f, y = height * 0.5f, z = depth * 0.5f;

  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  vertices.reserve(24);
  indices.reserve(36);

  // One quad per face: normal, tangent (u), bitangent (v)
  struct Face {
    float n[3], u[3], v[3];
  };
  const Face faces[6] = {
      {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}}, {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
      {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}}, {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},
      {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},  {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}},
  };
  const float half[3] = {x, y, z};

  for (const auto &f : faces) {
    const auto base = static_cast<uint32_t>(vertices.size());
    for (int corner = 0; corner < 4; ++corner) {
      float su = (corner == 1 || corner == 2) ? 1.0f : -1.0f;
      float sv = (corner >= 2) ? 1.0f : -1.0f;
      float p[3];
      for (int c = 0; c < 3; ++c)
        p[c] = (f.n[c] + f.u[c] * su + f.v[c] * sv) * half[c];
      vertices.push_back(makeVertex(p[0], p[1], p[2], f.n[0], f.n[1], f.n[2],
                                    su * 0.5f + 0.5f, 0.5f - sv * 0.5f));
    }
    indices.insert(indices.end(),
                   {base, base + 1, base + 2, base, base + 2, base + 3});
  }

  return makeMesh(vertices, indices);
}

std::shared_ptr<PhMesh3dResource> createPlane(float width, float depth) {
  const float x = width * 0.5f, z = depth * 0.5f;
  const std::vector<Vertex> vertices = {
      makeVertex(-x, 0, -z, 0, 1, 0, 0, 0),
      makeVertex(x, 0, -z, 0, 1, 0, 1, 0),
      makeVertex(x, 0, z, 0, 1, 0, 1, 1),
      makeVertex(-x, 0, z, 0, 1, 0, 0, 1),
  };
  const std::vector<uint32_t> indices = {0, 2, 1, 0, 3, 2};
  return makeMesh(vertices, indices);
}

std::shared_ptr<PhMesh3dResource> createSphere(float radius, int segments,
                                               int rings) {
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  vertices.reserve((rings + 1) * (segments + 1));

  for (int r = 0; r <= rings; ++r) {
    float phi = r * kPi / rings;
    float y = std::cos(phi), s = std::sin(phi);
    for (int i = 0; i <= segments; ++i) {
      float a = i * 2.0f * kPi / segments;
      float nx = std::cos(a) * s, nz = std::sin(a) * s;
      vertices.push_back(makeVertex(nx * radius, y * radius, nz * radius, nx, y,
                                    nz, static_cast<float>(i) / segments,
                                    static_cast<float>(r) / rings));
    }
  }
  for (int r = 0; r < rings; ++r) {
    for (int i = 0; i < segments; ++i) {
      uint32_t i0 = r * (segments + 1) + i;
      uint32_t i1 = i0 + segments + 1;
      indices.insert(indices.end(), {i0, i0 + 1, i1, i0 + 1, i1 + 1, i1});
    }
  }
  return makeMesh(vertices, indices);
}

std::shared_ptr<PhMesh3dResource> createCylinder(float radius, float height,
                                                 int segments) {
  const float h = height * 0.5f;
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;

  for (int i = 0; i <= segments; ++i) {
    float a = i * 2.0f * kPi / segments;
    float c = std::cos(a), s = std::sin(a);
    float u = static_cast<float>(i) / segments;
    vertices.push_back(makeVertex(c * radius, -h, s * radius, c, 0, s, u, 1));
    vertices.push_back(makeVertex(c * radius, h, s * radius, c, 0, s, u, 0));
  }
  for (int i = 0; i < segments; ++i) {
    uint32_t i0 = i * 2;
    indices.insert(indices.end(), {i0, i0 + 2, i0 + 1, i0 + 1, i0 + 2, i0 + 3});
  }

  appendCap(vertices, indices, radius, h, 1.0f, segments);
  appendCap(vertices, indices, radius, -h, -1.0f, segments);
  return makeMesh(vertices, indices);
}

std::shared_ptr<PhMesh3dResource> createCone(float radius, float height,
                                             int segments) {
  const float h = height * 0.5f;
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;

  // Slanted side normal: (cos*h, radius, sin*h) / len
  const float len = std::sqrt(h * 2.0f * h * 2.0f + radius * radius);
  const float ny = radius / len, nr = height / len;

  for (int i = 0; i <= segments; ++i) {
    float a = i * 2.0f * kPi / segments;
    float c = std::cos(a), s = std::sin(a);
    float u = static_cast<float>(i) / segments;
    vertices.push_back(
        makeVertex(c * radius, -h, s * radius, c * nr, ny, s * nr, u, 1));
    vertices.push_back(makeVertex(0, h, 0, c * nr, ny, s * nr, u, 0));
  }
  for (int i = 0; i < segments; ++i) {
    uint32_t i0 = i * 2;
    indices.insert(indices.end(), {i0, i0 + 2, i0 + 1});
  }

  appendCap(vertices, indices, radius, -h, -1.0f, segments);
  return makeMesh(vertices, indices);
}

std::shared_ptr<PhMesh3dResource> createTorus(float radius, float tubeRadius,
                                              int segments, int rings) {
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  vertices.reserve((segments + 1) * (rings + 1));

  for (int i = 0; i <= segments; ++i) {
    float a = i * 2.0f * kPi / segments;
    float ca = std::cos(a), sa = std::sin(a);
    for (int r = 0; r <= rings; ++r) {
      float b = r * 2.0f * kPi / rings;
      float cb = std::cos(b), sb = std::sin(b);
      float nx = ca * cb, ny = sb, nz = sa * cb;
      vertices.push_back(makeVertex(
          ca * (radius + cb * tubeRadius), sb * tubeRadius,
          sa * (radius + cb * tubeRadius), nx, ny, nz,
          static_cast<float>(i) / segments, static_cast<float>(r) / rings));
    }
  }
  for (int i = 0; i < segments; ++i) {
    for (int r = 0; r < rings; ++r) {
      uint32_t i0 = i * (rings + 1) + r;
      uint32_t i1 = i0 + rings + 1;
      indices.insert(indices.end(), {i0, i1, i0 + 1, i0 + 1, i1, i1 + 1});
    }
  }
  return makeMesh(vertices, indices);
}

} // namespace PhPrimitiveMesh3d
