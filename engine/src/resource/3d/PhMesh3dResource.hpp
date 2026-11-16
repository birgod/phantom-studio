#pragma once

#include "core/PhByteArray.hpp"
#include "core/PhMesh3d.hpp"
#include "math/PhAABB.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMeshProjection.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <vector>

class PhGpuBuffer;

/**
 * @brief 3d mesh geometry resource
 *
 * PhMesh3dResource wraps a PhMesh3d (CPU geometry) with GPU buffer resources
 * and resource lifecycle. The geometry itself lives in PhMesh3d so it can be
 * generated / processed / passed around GPU-free.
 */
class PH_API PhMesh3dResource : public PhResource {
public:
  // Canonical geometry types live on PhMesh3d; aliased here for call sites that
  // describe the GPU vertex layout in terms of the mesh resource.
  using Vertex = PhMesh3d::Vertex;
  using PhSubMesh3d = PhMesh3d::PhSubMesh3d;
  using Topology = PhMesh3d::Topology;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMesh3dResource();
  // A resource holding geometry built elsewhere (PhPrimitiveMesh3d, an
  // importer).
  explicit PhMesh3dResource(std::shared_ptr<PhMesh3d> mesh);
  ~PhMesh3dResource() override;

  // Delete copy and move
  PhMesh3dResource(const PhMesh3dResource &) = delete;
  PhMesh3dResource &operator=(const PhMesh3dResource &) = delete;
  PhMesh3dResource(PhMesh3dResource &&) = delete;
  PhMesh3dResource &operator=(PhMesh3dResource &&) = delete;

  /**
   * @brief Replace the CPU geometry (drops any GPU buffers)
   */
  void setMesh(std::shared_ptr<PhMesh3d> mesh);

  /**
   * @brief Get the CPU geometry (never null)
   */
  const std::shared_ptr<PhMesh3d> &getMesh() const;

  // The mesh drawn orthographically in its local coordinates, with the mapping
  // back from pixels and the surface under each of `probes`. Throws when
  // there is nothing to draw.
  PhMeshProjection::Result
  project(const PhMeshProjection::View &view,
          const std::vector<PhVector2f> &probes = {}) const;

  // Geometry accessors delegating to the held PhMesh3d.
  const PhByteArray &getVertexData() const;
  const PhByteArray &getIndexData() const;
  uint32_t getVertexCount() const;
  uint32_t getIndexCount() const;
  Topology getTopology() const;
  const std::vector<PhSubMesh3d> &getSubMeshes() const;

  // Local-space axis-aligned bounds (see PhMesh3d::getLocalBounds), or the
  // ones given, for a mesh whose vertices are moved where the CPU does not
  // see them (skinned on the GPU).
  const PhAABB &getLocalBounds() const;
  void setLocalBounds(const PhAABB &bounds);

  // Its vertex buffer is written by a compute shader too (GPU skinning). Set
  // before the GPU buffers are made.
  void setGpuWritable(bool writable);

  // GPU resources
  /**
   * @brief Prepare GPU buffers from vertex/index data
   */
  void prepareGpuResources();

  /**
   * @brief Get vertex buffer
   */
  PhGpuBuffer *getVertexBuffer() const;

  /**
   * @brief Get index buffer
   */
  PhGpuBuffer *getIndexBuffer() const;

  /**
   * @brief Check if GPU resources are ready
   */
  bool isGpuReady() const;

protected:
  void onEnable() override;
  void onDisable() override;
};
