#include "render/PhMeshVertices.hpp"

#include "gpu/PhGpuPipeline.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace {

using Vertex = PhMesh3d::Vertex;
using Part = PhMeshVertexPart;

// False where it is no such share.
bool packColor(float value, uint8_t &to) {
  constexpr float kSame = 0.01f;
  const float scaled = value * 255.0f;
  // Said so that what is no number is not one.
  if (!(scaled > -kSame && scaled < 255.0f + kSame))
    return false;
  to = static_cast<uint8_t>(scaled + 0.5f);
  return std::abs(scaled - static_cast<float>(to)) < kSame;
}

// Where nothing says which way it faces it is zero, and stays that.
bool packNormal(const PhVector3f &normal, int16_t (&to)[4]) {
  const float length = normal.dot(normal);
  if (length != 0.0f && !(length > 0.25f && length < 1.001f))
    return false;
  for (int axis = 0; axis < 3; ++axis) {
    const float value = std::clamp(normal[axis], -1.0f, 1.0f) * 32767.0f;
    to[axis] = static_cast<int16_t>(value + (value < 0.0f ? -0.5f : 0.5f));
  }
  to[3] = 0;
  return true;
}

struct Place {
  PhGpuVertexFormat format;
  size_t offset;
};

Place placeOf(PhMeshVertexLayout layout, Part part) {
  const bool packed = layout == PhMeshVertexLayout::Packed;
  switch (part) {
  case Part::Normal:
    return packed ? Place{PhGpuVertexFormat::Short4Norm,
                          offsetof(PhPackedMeshVertex, normal)}
                  : Place{PhGpuVertexFormat::Float3, offsetof(Vertex, normal)};
  case Part::Color:
    return packed ? Place{PhGpuVertexFormat::UByte4Norm,
                          offsetof(PhPackedMeshVertex, color)}
                  : Place{PhGpuVertexFormat::Float4, offsetof(Vertex, color)};
  case Part::TexCoord:
    return {PhGpuVertexFormat::Float2,
            packed ? offsetof(PhPackedMeshVertex, texCoord)
                   : offsetof(Vertex, texCoord)};
  case Part::Position:
    break;
  }
  return {PhGpuVertexFormat::Float3,
          packed ? offsetof(PhPackedMeshVertex, position)
                 : offsetof(Vertex, position)};
}

} // namespace

std::optional<PhByteArray> phPackMeshVertices(const PhMesh3d &mesh) {
  const auto vertices = mesh.vertices();
  PhByteArray packed(vertices.size() * sizeof(PhPackedMeshVertex));
  auto *to = reinterpret_cast<PhPackedMeshVertex *>(packed.data());
  for (const Vertex &from : vertices) {
    to->position = from.position;
    to->texCoord = from.texCoord;
    if (!packNormal(from.normal, to->normal) ||
        !packColor(from.color.r, to->color[0]) ||
        !packColor(from.color.g, to->color[1]) ||
        !packColor(from.color.b, to->color[2]) ||
        !packColor(from.color.a, to->color[3]))
      return std::nullopt;
    ++to;
  }
  return packed;
}

void phTakeMeshVertices(PhGpuGraphicsPipelineDesc &pipeline,
                        PhMeshVertexLayout layout,
                        std::initializer_list<PhMeshVertexPart> parts) {
  PhGpuVertexBinding buffer;
  buffer.binding = static_cast<uint32_t>(pipeline.vertexBindings.size());
  buffer.stride = layout == PhMeshVertexLayout::Packed
                      ? sizeof(PhPackedMeshVertex)
                      : sizeof(Vertex);
  buffer.inputRate = PhGpuVertexInputRate::Vertex;
  pipeline.vertexBindings.push_back(buffer);
  for (const Part part : parts) {
    const Place place = placeOf(layout, part);
    PhGpuVertexAttribute attribute;
    attribute.location =
        static_cast<uint32_t>(pipeline.vertexAttributes.size());
    attribute.binding = buffer.binding;
    attribute.format = place.format;
    attribute.offset = static_cast<uint32_t>(place.offset);
    pipeline.vertexAttributes.push_back(attribute);
  }
}