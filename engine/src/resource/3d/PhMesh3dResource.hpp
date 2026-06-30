#pragma once

#include "PhAABB.hpp"
#include "PhApi.hpp"
#include "PhByteArray.hpp"
#include "PhColor.hpp"
#include "PhResource.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhGpuBuffer;

/**
 * @brief 3d mesh geometry resource
 *
 * PhMesh3dResource manages vertex and index data for a single mesh,
 * along with GPU buffer resources.
 */
class PH_API PhMesh3dResource : public PhResource {
public:
  struct Vertex {
    PhVector3f position; // offset 0, 12 bytes
    PhVector3f normal;   // offset 12, 12 bytes
    PhColor color;       // offset 24, 16 bytes
    PhVector2f texCoord; // offset 40, 8 bytes
  };

  struct PhSubMesh3d {
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    int32_t vertexOffset = 0;
    uint32_t materialSlotIndex = 0;
  };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMesh3dResource();
  ~PhMesh3dResource() override;

  // Delete copy and move
  PhMesh3dResource(const PhMesh3dResource &) = delete;
  PhMesh3dResource &operator=(const PhMesh3dResource &) = delete;
  PhMesh3dResource(PhMesh3dResource &&) = delete;
  PhMesh3dResource &operator=(PhMesh3dResource &&) = delete;

  // Vertex and index data
  /**
   * @brief Set vertex data
   * @param data Vertex data as byte array
   * @param count Number of vertices
   */
  void setVertexData(const PhByteArray &data, uint32_t count);

  /**
   * @brief Set index data
   * @param data Index data as byte array (uint32_t indices)
   * @param count Number of indices
   */
  void setIndexData(const PhByteArray &data, uint32_t count);

  /**
   * @brief Get vertex data
   */
  const PhByteArray &getVertexData() const;

  /**
   * @brief Get index data
   */
  const PhByteArray &getIndexData() const;

  /**
   * @brief Get vertex count
   */
  uint32_t getVertexCount() const;

  /**
   * @brief Get index count
   */
  uint32_t getIndexCount() const;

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

  // SubMesh
  void addSubMesh(PhSubMesh3d subMesh);
  const std::vector<PhSubMesh3d> &getSubMeshes() const;
  void clearSubMeshes();

  // Local-space axis-aligned bounds, computed lazily from the vertex data and
  // cached (invalidated on setVertexData). Used for ray-pick broad-phase.
  const PhAABB &getLocalBounds() const;

protected:
  void onEnable() override;
  void onDisable() override;
};
