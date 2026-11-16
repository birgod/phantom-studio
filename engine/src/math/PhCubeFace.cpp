#include "math/PhCubeFace.hpp"

#include "math/PhProjection3d.hpp"

namespace PhCubeFace {

void basis(uint32_t face, PhVector3f &tangent, PhVector3f &bitangent,
           PhVector3f &normal) {
  static const PhVector3f normals[Count] = {{1, 0, 0},  {-1, 0, 0}, {0, 1, 0},
                                            {0, -1, 0}, {0, 0, 1},  {0, 0, -1}};
  static const PhVector3f tangents[Count] = {{0, 0, -1}, {0, 0, 1}, {1, 0, 0},
                                             {1, 0, 0},  {1, 0, 0}, {-1, 0, 0}};
  static const PhVector3f bitangents[Count] = {
      {0, 1, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, -1}, {0, 1, 0}, {0, 1, 0}};
  const uint32_t index = face % Count;
  tangent = tangents[index];
  bitangent = bitangents[index];
  normal = normals[index];
}

PhMatrix4f viewProjection(uint32_t face, const PhVector3f &position,
                          float nearPlane, float farPlane) {
  PhVector3f tangent;
  PhVector3f bitangent;
  PhVector3f normal;
  basis(face, tangent, bitangent, normal);

  // Built from the basis rather than from a lookAt, so the frame is exactly the
  // one the shading reconstructs. Rows are the view axes; the view looks along
  // -normal, so the third row is -normal.
  PhMatrix4f view = PhMatrix4f::Identity();
  const PhVector3f rows[3] = {tangent, bitangent, -normal};
  for (int r = 0; r < 3; ++r) {
    view(r, 0) = rows[r].x();
    view(r, 1) = rows[r].y();
    view(r, 2) = rows[r].z();
    view(r, 3) = -rows[r].dot(position);
  }

  PhProjection3d projection;
  projection.setPerspective(90.0f, 1.0f, nearPlane, farPlane);
  return projection.getMatrix() * view;
}

} // namespace PhCubeFace
