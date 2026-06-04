#pragma once

#include "Ph3dCodec.hpp"
#include "PhResourceContainer.hpp"
#include "PhTransform.hpp"
#include <memory>
#include <string>
#include <vector>

class PhCameraComponent3d;
class PhLightComponent3d;
class PhMaterial3d;
class PhMesh3d;
class PhPbrMaterial3d;
class PhTexture;

/**
 * 3D scene contents loaded from a compound asset.
 *
 * This is not a runtime PhScene3d. It is a resource container for imported or
 * generated 3D contents such as meshes, materials, textures, cameras, lights,
 * and source node hierarchy.
 */
class PH_API PhSceneContainer3d : public PhResourceContainer {
public:
  struct MeshEntry {
    std::string id;
    std::string name;
    std::shared_ptr<PhMesh3d> mesh;
  };

  struct MaterialEntry {
    std::string id;
    std::string name;
    std::shared_ptr<PhPbrMaterial3d> material;
  };

  struct TextureEntry {
    std::string id;
    std::string name;
    std::shared_ptr<PhTexture> texture;
  };

  struct CameraEntry {
    std::string id;
    std::string name;
    std::shared_ptr<PhCameraComponent3d> camera;
  };

  struct LightEntry {
    std::string id;
    std::string name;
    std::shared_ptr<PhLightComponent3d> light;
  };

  struct Primitive {
    std::string id;
    std::string meshId;
    std::string materialId;
  };

  struct Node {
    std::string id;
    std::string name;
    PhTransformf transform;
    std::vector<std::string> primitiveIds;
    std::string cameraId;
    std::string lightId;
    std::vector<std::string> childIds;
  };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSceneContainer3d();
  ~PhSceneContainer3d() override;

  PhSceneContainer3d(const PhSceneContainer3d &) = delete;
  PhSceneContainer3d &operator=(const PhSceneContainer3d &) = delete;
  PhSceneContainer3d(PhSceneContainer3d &&) = delete;
  PhSceneContainer3d &operator=(PhSceneContainer3d &&) = delete;

  bool addMesh(const std::string &id, const std::string &name,
               std::shared_ptr<PhMesh3d> mesh);
  bool addMaterial(const std::string &id, const std::string &name,
                   std::shared_ptr<PhPbrMaterial3d> material);
  bool addTexture(const std::string &id, const std::string &name,
                  std::shared_ptr<PhTexture> texture);
  bool addCamera(const std::string &id, const std::string &name,
                 std::shared_ptr<PhCameraComponent3d> camera);
  bool addLight(const std::string &id, const std::string &name,
                std::shared_ptr<PhLightComponent3d> light);
  bool addPrimitive(Primitive primitive);
  bool addNode(Node node);

  bool loadFromFile(const std::string &filepath);
  bool loadSource(const std::string &path) override;
  void prepareGpuResources();

  std::shared_ptr<PhMesh3d> getMesh(const std::string &id) const;
  std::shared_ptr<PhPbrMaterial3d> getMaterial(const std::string &id) const;
  std::shared_ptr<PhTexture> getTexture(const std::string &id) const;
  const Primitive *getPrimitive(const std::string &id) const;
  const Node *getNode(const std::string &id) const;

  const std::vector<MeshEntry> &getMeshes() const;
  const std::vector<MaterialEntry> &getMaterials() const;
  const std::vector<TextureEntry> &getTextures() const;
  const std::vector<CameraEntry> &getCameras() const;
  const std::vector<LightEntry> &getLights() const;
  const std::vector<Primitive> &getPrimitives() const;
  const std::vector<Node> &getNodes() const;

  size_t getMeshCount() const;
  size_t getMaterialCount() const;
  size_t getTextureCount() const;
  size_t getCameraCount() const;
  size_t getLightCount() const;
  size_t getPrimitiveCount() const;
  size_t getNodeCount() const;

  bool isLoaded() const;
  bool isGpuReady() const;

  // Convert all primitives into a single PhMesh3d with SubMeshes.
  // MaterialSlot indices correspond to toMaterialList() order.
  std::shared_ptr<PhMesh3d> toMesh3d() const;
  std::vector<std::shared_ptr<PhMaterial3d>> toMaterialList() const;

  void clearSceneContents();

protected:
  void onEnable() override;
  void onDisable() override;

private:
  bool applyDecodeResult(Ph3dDecodeResult &&result);
};
