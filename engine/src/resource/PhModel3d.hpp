#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include <memory>
#include <string>
#include <vector>

class PhMesh3d;
class PhMaterial3d;
class PhTexture;

/**
 * @brief 3d model resource
 *
 * PhModel3d manages a collection of meshes, materials, and textures
 * loaded from glTF, FBX, or OBJ files.
 */
class PH_API PhModel3d : public PhResource {
public:
  struct SubMesh {
    std::shared_ptr<PhMesh3d> mesh;
    std::shared_ptr<PhMaterial3d> material;
    std::shared_ptr<PhTexture> texture;
  };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhModel3d();
  ~PhModel3d() override;

  // Delete copy and move
  PhModel3d(const PhModel3d &) = delete;
  PhModel3d &operator=(const PhModel3d &) = delete;
  PhModel3d(PhModel3d &&) = delete;
  PhModel3d &operator=(PhModel3d &&) = delete;

  // Loading
  /**
   * @brief Load model from glTF/FBX/OBJ file
   * @param filepath Path to model file
   * @return true if successful
   */
  bool loadFromFile(const std::string &filepath);

  // GPU resources
  /**
   * @brief Prepare GPU resources for all meshes
   */
  void prepareGpuResources();

  // SubMesh access
  /**
   * @brief Get number of submeshes
   */
  size_t getSubMeshCount() const;

  /**
   * @brief Get submesh by index
   */
  const SubMesh &getSubMesh(size_t index) const;

  /**
   * @brief Get all submeshes
   */
  const std::vector<SubMesh> &getSubMeshes() const;

  // Model info
  /**
   * @brief Check if model is loaded
   */
  bool isLoaded() const;

  /**
   * @brief Check if GPU resources are ready
   */
  bool isGpuReady() const;

protected:
  void enabled() override;
  void disabled() override;

private:
  bool loadGltf(const std::string &filepath);
  bool loadFbx(const std::string &filepath);
};
