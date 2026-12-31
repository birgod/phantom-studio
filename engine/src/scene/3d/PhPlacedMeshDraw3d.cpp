#include "scene/3d/PhPlacedMeshDraw3d.hpp"

#include "gpu/PhGpuCommandBuffer.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <algorithm>
#include <vector>

void phDrawPlacedMesh(
    const PhRender3dContext &context, const PhMesh3dResource::View &mesh,
    const PhMeshPlacements &placements, bool mirrored, size_t slots,
    const std::function<PhSurfaceMaterial3dResource *(size_t slot)>
        &materialAt) {
  if (!placements || !mesh)
    return;
  auto *vertices = mesh.vertexBuffer();
  auto *indices = mesh.indexBuffer();
  if (!vertices || !indices)
    return;

  struct Draw {
    PhSurfaceMaterial3dResource *material = nullptr;
    uint32_t indexCount = 0;
    uint32_t firstIndex = 0;
    int32_t vertexOffset = 0;
  };
  const bool transparent = context.pass == PhRender3dPass::Transparent;
  std::vector<Draw> draws;
  const auto add = [&](size_t slot, uint32_t count, uint32_t first,
                       int32_t offset) {
    if (auto *material = materialAt(slot);
        material && material->isTransparent() == transparent &&
        (!context.onlyScattering || material->scattersLight()))
      draws.push_back({material, count, first, offset});
  };
  const auto &subMeshes = mesh.mesh().subMeshes();
  if (subMeshes.empty())
    for (size_t slot = 0; slot < slots; ++slot)
      add(slot, mesh.mesh().indexCount(), 0, 0);
  for (const auto &sub : subMeshes)
    add(sub.materialSlotIndex, sub.indexCount, sub.firstIndex,
        sub.vertexOffset);
  if (draws.empty())
    return;
  if (transparent)
    std::ranges::stable_sort(draws, {}, [](const Draw &draw) {
      return std::pair(draw.material->renderOrder(),
                       !draw.material->replacesWhatIsBehind());
    });

  PhMaterialRenderContext drawn;
  drawn.mvp = context.viewProjection;
  drawn.modelMatrix = PhMatrix4f::Identity();
  drawn.viewProjection = context.viewProjection;
  drawn.cameraPosition = context.cameraPosition;
  drawn.time = context.time;
  drawn.fog = context.fog;
  drawn.lighting = context.lighting;
  drawn.shadingMode = context.shadingMode;
  drawn.topology = mesh.mesh().topology();
  drawn.vertexLayout = mesh.vertexLayout();
  drawn.secondTexCoords = mesh.secondTexCoordBuffer();
  drawn.sampleCount = context.sampleCount;
  drawn.mirrored = mirrored;
  drawn.viewport = context.viewport();
  drawn.sceneDepth = context.sceneDepth;
  drawn.sceneColor = context.sceneColor;
  drawn.given = context.given;

  // What hides what is behind it needs no order.
  PhMeshPlacements placed = placements;
  if (!transparent)
    placed.order = nullptr;
  PhGpuCommandBuffer &commands = context.commandBuffer;
  commands.bindVertexBuffer(0, *vertices, 0);
  commands.bindIndexBuffer(*indices, 0, false);
  for (const Draw &draw : draws)
    draw.material->eachTurn(drawn, [&] {
      if (draw.material->bindPlaced(commands, drawn, placed))
        commands.drawIndexed(draw.indexCount, placed.count, draw.firstIndex,
                             draw.vertexOffset, 0);
    });
}
