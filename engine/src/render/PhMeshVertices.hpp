#pragma once

#include "core/PhByteArray.hpp"
#include "core/PhMesh3d.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <initializer_list>
#include <optional>

struct PhGpuGraphicsPipelineDesc;

// How the vertices of a mesh lie in its vertex buffer
// (PhMesh3dResource::View::vertexLayout). To a vertex shader both are the same,
// but a pipeline is made for one of them.
enum class PhMeshVertexLayout : uint8_t {
  Full,  // PhMesh3d::Vertex
  Packed // PhPackedMeshVertex
};

// Most of what drawing many triangles takes is to read their vertices from
// memory.
struct PhPackedMeshVertex {
  PhVector3f position;
  int16_t normal[4]; // of 32767; the last is not used
  uint8_t color[4];
  PhVector2f texCoord;
};
static_assert(sizeof(PhPackedMeshVertex) == 32,
              "surface_points.hlsli reads it, too");

// The same as PhPackedMeshVertex; none where one of them would not be: a colour
// brighter than 1 or finer than a picture's, a normal that is no direction.
PH_API std::optional<PhByteArray> phPackMeshVertices(const PhMesh3d &mesh);

enum class PhMeshVertexPart : uint8_t { Position, Normal, Color, TexCoord };

// Has a pipeline take those parts of a mesh's vertices as its next attributes,
// from its next vertex buffer.
PH_API void
phTakeMeshVertices(PhGpuGraphicsPipelineDesc &pipeline,
                   PhMeshVertexLayout layout,
                   std::initializer_list<PhMeshVertexPart> parts = {
                       PhMeshVertexPart::Position, PhMeshVertexPart::Normal,
                       PhMeshVertexPart::Color, PhMeshVertexPart::TexCoord});