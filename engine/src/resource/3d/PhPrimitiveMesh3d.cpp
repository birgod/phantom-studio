#include "PhPrimitiveMesh3d.hpp"
#include "PhMesh3d.hpp"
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

std::shared_ptr<PhMesh3d> makeGeometry(const std::vector<Vertex> &vertices,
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

  return mesh;
}

// Cap disc in the XZ plane at the given height, facing ny (+1 or -1).
void appendCap(std::vector<Vertex> &vertices, std::vector<uint32_t> &indices,
               float radius, float y, float ny, int segments) {
  const auto center = static_cast<uint32_t>(vertices.size());
  vertices.push_back(makeVertex(0, y, 0, 0, ny, 0, 0.5f, 0.5f));
  for (int i = 0; i <= segments; ++i) {
    float a = i * 2.0f * kPi / segments;
    float c = std::cos(a), s = std::sin(a);
    // Laid out as the box's top and bottom faces.
    vertices.push_back(makeVertex(c * radius, y, s * radius, 0, ny, 0,
                                  0.5f - c * 0.5f, 0.5f + ny * s * 0.5f));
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

// Resource wrapper shared by all createX helpers.
std::shared_ptr<PhMesh3dResource> wrap(std::shared_ptr<PhMesh3d> mesh) {
  auto resource = std::make_shared<PhMesh3dResource>();
  resource->setMesh(std::move(mesh));
  return resource;
}

} // namespace

std::shared_ptr<PhMesh3d> makeBoxGeometry(float width, float height,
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
      // Left handed, a face's right as seen from outside is -u.
      vertices.push_back(makeVertex(p[0], p[1], p[2], f.n[0], f.n[1], f.n[2],
                                    0.5f - su * 0.5f, 0.5f - sv * 0.5f));
    }
    indices.insert(indices.end(),
                   {base, base + 1, base + 2, base, base + 2, base + 3});
  }

  return makeGeometry(vertices, indices);
}

std::shared_ptr<PhMesh3d> makePlaneGeometry(float width, float depth) {
  const float x = width * 0.5f, z = depth * 0.5f;
  const std::vector<Vertex> vertices = {
      makeVertex(-x, 0, -z, 0, 1, 0, 1, 0),
      makeVertex(x, 0, -z, 0, 1, 0, 0, 0),
      makeVertex(x, 0, z, 0, 1, 0, 0, 1),
      makeVertex(-x, 0, z, 0, 1, 0, 1, 1),
  };
  const std::vector<uint32_t> indices = {0, 2, 1, 0, 3, 2};
  return makeGeometry(vertices, indices);
}

std::shared_ptr<PhMesh3d> makeQuadGeometry(float width, float height) {
  const float x = width * 0.5f, y = height * 0.5f;
  // V=0 on the top edge: the sampler reads V upwards from the first row, so the
  // top of the picture belongs on the top of the quad.
  const std::vector<Vertex> vertices = {
      makeVertex(-x, -y, 0, 0, 0, 1, 1, 1),
      makeVertex(x, -y, 0, 0, 0, 1, 0, 1),
      makeVertex(x, y, 0, 0, 0, 1, 0, 0),
      makeVertex(-x, y, 0, 0, 0, 1, 1, 0),
  };
  const std::vector<uint32_t> indices = {0, 1, 2, 0, 2, 3};
  return makeGeometry(vertices, indices);
}

std::shared_ptr<PhMesh3d> makeSphereGeometry(float radius, int segments,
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
  return makeGeometry(vertices, indices);
}

std::shared_ptr<PhMesh3d> makeCylinderGeometry(float radius, float height,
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
    indices.insert(indices.end(), {i0, i0 + 1, i0 + 2, i0 + 1, i0 + 3, i0 + 2});
  }

  appendCap(vertices, indices, radius, h, 1.0f, segments);
  appendCap(vertices, indices, radius, -h, -1.0f, segments);
  return makeGeometry(vertices, indices);
}

std::shared_ptr<PhMesh3d> makeConeGeometry(float radius, float height,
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
    indices.insert(indices.end(), {i0, i0 + 1, i0 + 2});
  }

  appendCap(vertices, indices, radius, -h, -1.0f, segments);
  return makeGeometry(vertices, indices);
}

std::shared_ptr<PhMesh3d> makeTorusGeometry(float radius, float tubeRadius,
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
          static_cast<float>(i) / segments,
          1.0f - static_cast<float>(r) / rings));
    }
  }
  for (int i = 0; i < segments; ++i) {
    for (int r = 0; r < rings; ++r) {
      uint32_t i0 = i * (rings + 1) + r;
      uint32_t i1 = i0 + rings + 1;
      indices.insert(indices.end(), {i0, i0 + 1, i1, i0 + 1, i1 + 1, i1});
    }
  }
  return makeGeometry(vertices, indices);
}

std::shared_ptr<PhMesh3d> makeCapsuleGeometry(float radius, float height,
                                              int segments, int rings) {
  const float h = height * 0.5f;

  // Latitude rings from top pole to bottom pole: the two hemispheres share the
  // equator with the cylinder wall, whose two rings (y=+h and y=-h, both at
  // full radius with horizontal normals) bound the straight section.
  struct Ring {
    float y, radius, ny, nr, v;
  };
  std::vector<Ring> ringList;
  ringList.reserve(2 * (rings + 1));
  for (int j = 0; j <= rings; ++j) {
    const float phi = (static_cast<float>(j) / rings) * (kPi * 0.5f);
    const float ny = std::cos(phi), nr = std::sin(phi);
    ringList.push_back({h + radius * ny, radius * nr, ny, nr, 0.0f});
  }
  for (int j = 0; j <= rings; ++j) {
    const float phi =
        kPi * 0.5f + (static_cast<float>(j) / rings) * (kPi * 0.5f);
    const float ny = std::cos(phi), nr = std::sin(phi);
    ringList.push_back({-h + radius * ny, radius * nr, ny, nr, 0.0f});
  }
  const auto ringCount = static_cast<int>(ringList.size());
  for (int k = 0; k < ringCount; ++k)
    ringList[k].v = static_cast<float>(k) / (ringCount - 1);

  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  vertices.reserve(ringCount * (segments + 1));
  for (const auto &ring : ringList) {
    for (int i = 0; i <= segments; ++i) {
      const float a = i * 2.0f * kPi / segments;
      const float c = std::cos(a), s = std::sin(a);
      vertices.push_back(makeVertex(c * ring.radius, ring.y, s * ring.radius,
                                    c * ring.nr, ring.ny, s * ring.nr,
                                    static_cast<float>(i) / segments, ring.v));
    }
  }
  for (int k = 0; k < ringCount - 1; ++k) {
    for (int i = 0; i < segments; ++i) {
      uint32_t i0 = k * (segments + 1) + i;
      uint32_t i1 = i0 + segments + 1;
      indices.insert(indices.end(), {i0, i0 + 1, i1, i0 + 1, i1 + 1, i1});
    }
  }
  return makeGeometry(vertices, indices);
}

std::shared_ptr<PhMesh3d> makeEllipsoidGeometry(float radiusX, float radiusY,
                                                float radiusZ, int segments,
                                                int rings) {
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  vertices.reserve((rings + 1) * (segments + 1));

  for (int r = 0; r <= rings; ++r) {
    const float phi = r * kPi / rings;
    const float uy = std::cos(phi), us = std::sin(phi);
    for (int i = 0; i <= segments; ++i) {
      const float a = i * 2.0f * kPi / segments;
      const float ux = std::cos(a) * us, uz = std::sin(a) * us;
      // Ellipsoid surface normal is the gradient (x/rx^2, y/ry^2, z/rz^2).
      float nx = ux / radiusX, ny = uy / radiusY, nz = uz / radiusZ;
      const float inv = 1.0f / std::sqrt(nx * nx + ny * ny + nz * nz + 1e-20f);
      nx *= inv;
      ny *= inv;
      nz *= inv;
      vertices.push_back(makeVertex(
          ux * radiusX, uy * radiusY, uz * radiusZ, nx, ny, nz,
          static_cast<float>(i) / segments, static_cast<float>(r) / rings));
    }
  }
  for (int r = 0; r < rings; ++r) {
    for (int i = 0; i < segments; ++i) {
      uint32_t i0 = r * (segments + 1) + i;
      uint32_t i1 = i0 + segments + 1;
      indices.insert(indices.end(), {i0, i0 + 1, i1, i0 + 1, i1 + 1, i1});
    }
  }
  return makeGeometry(vertices, indices);
}

std::shared_ptr<PhMesh3dResource> createBox(float width, float height,
                                            float depth) {
  return wrap(makeBoxGeometry(width, height, depth));
}

std::shared_ptr<PhMesh3dResource> createPlane(float width, float depth) {
  return wrap(makePlaneGeometry(width, depth));
}

std::shared_ptr<PhMesh3dResource> createSphere(float radius, int segments,
                                               int rings) {
  return wrap(makeSphereGeometry(radius, segments, rings));
}

std::shared_ptr<PhMesh3dResource> createCylinder(float radius, float height,
                                                 int segments) {
  return wrap(makeCylinderGeometry(radius, height, segments));
}

std::shared_ptr<PhMesh3dResource> createCone(float radius, float height,
                                             int segments) {
  return wrap(makeConeGeometry(radius, height, segments));
}

std::shared_ptr<PhMesh3dResource> createTorus(float radius, float tubeRadius,
                                              int segments, int rings) {
  return wrap(makeTorusGeometry(radius, tubeRadius, segments, rings));
}

std::shared_ptr<PhMesh3dResource> createCapsule(float radius, float height,
                                                int segments, int rings) {
  return wrap(makeCapsuleGeometry(radius, height, segments, rings));
}

std::shared_ptr<PhMesh3dResource> createEllipsoid(float radiusX, float radiusY,
                                                  float radiusZ, int segments,
                                                  int rings) {
  return wrap(
      makeEllipsoidGeometry(radiusX, radiusY, radiusZ, segments, rings));
}

std::shared_ptr<PhMesh3dResource> unitBox() {
  static const std::shared_ptr<PhMesh3dResource> mesh = createBox(1, 1, 1);
  return mesh;
}

std::shared_ptr<PhMesh3dResource> unitSphere() {
  static const std::shared_ptr<PhMesh3dResource> mesh = createSphere(0.5f);
  return mesh;
}

std::shared_ptr<PhMesh3dResource> unitCylinder() {
  static const std::shared_ptr<PhMesh3dResource> mesh =
      createCylinder(0.5f, 1.0f);
  return mesh;
}

std::shared_ptr<PhMesh3dResource> unitPlane() {
  static const std::shared_ptr<PhMesh3dResource> mesh = createPlane(1, 1);
  return mesh;
}

} // namespace PhPrimitiveMesh3d
