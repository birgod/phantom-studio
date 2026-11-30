#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "math/PhTransform.hpp"
#include "resource/PhResourceContainer.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhAnimationClipResource;
class PhCameraComponent3d;
class PhLightComponent3d;
class PhMaterial3dResource;
class PhMesh3dResource;
class PhNode3d;
class PhSkin3dResource;
class PhTextureResource;

/**
 * 3D scene contents loaded from a compound asset.
 *
 * This is not a runtime PhScene3d. It is a resource container for imported or
 * generated 3D contents such as meshes, materials, textures, cameras, lights,
 * and source node hierarchy.
 */
class PH_API PhSceneContainer3dResource : public PhResourceContainer {
public:
  struct MeshEntry {
    std::string id;
    std::string name;
    std::shared_ptr<PhMesh3dResource> mesh;
  };

  struct MaterialEntry {
    std::string id;
    std::string name;
    std::shared_ptr<PhMaterial3dResource> material;
  };

  struct TextureEntry {
    std::string id;
    std::string name;
    std::shared_ptr<PhTextureResource> texture;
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

  struct SkinEntry {
    std::string id;
    std::string name;
    std::shared_ptr<PhSkin3dResource> skin;
  };

  struct AnimationEntry {
    std::string id;
    std::string name;
    std::shared_ptr<PhAnimationClipResource> clip;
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
    // The skin that deforms this node's primitives; their joints are named by
    // path under the container's single root.
    std::string skinId;
    std::vector<std::string> childIds;
    // The node's index in the file (Ph3dDecodeNode::source); -1 for none.
    int source = -1;
  };

  // Where a node's primitives are drawn when it is built: on the node itself
  // when it draws one and has no children, else each on a child of its own,
  // named so (a name a path finds).
  static bool drawsOnItself(size_t primitives, size_t children) {
    return primitives == 1 && children == 0;
  }
  static std::string primitiveNodeName(const std::string &primitiveId);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSceneContainer3dResource();
  ~PhSceneContainer3dResource() override;

  PhSceneContainer3dResource(const PhSceneContainer3dResource &) = delete;
  PhSceneContainer3dResource &
  operator=(const PhSceneContainer3dResource &) = delete;
  PhSceneContainer3dResource(PhSceneContainer3dResource &&) = delete;
  PhSceneContainer3dResource &operator=(PhSceneContainer3dResource &&) = delete;

  bool addMesh(const std::string &id, const std::string &name,
               std::shared_ptr<PhMesh3dResource> mesh);
  bool addMaterial(const std::string &id, const std::string &name,
                   std::shared_ptr<PhMaterial3dResource> material);
  bool addTexture(const std::string &id, const std::string &name,
                  std::shared_ptr<PhTextureResource> texture);
  bool addCamera(const std::string &id, const std::string &name,
                 std::shared_ptr<PhCameraComponent3d> camera);
  bool addLight(const std::string &id, const std::string &name,
                std::shared_ptr<PhLightComponent3d> light);
  bool addSkin(const std::string &id, const std::string &name,
               std::shared_ptr<PhSkin3dResource> skin);
  bool addAnimation(const std::string &id, const std::string &name,
                    std::shared_ptr<PhAnimationClipResource> clip);
  bool addPrimitive(Primitive primitive);
  bool addNode(Node node);

  // A container of the type that claims the file -- a format with its own
  // (a VRM's) or this one -- not loaded yet. What reads a file outside the
  // asset server goes through here, or a format's own parts go missing.
  static std::shared_ptr<PhSceneContainer3dResource>
  createFor(const std::string &path);

  bool loadFromFile(const std::string &filepath);
  // A mesh or an image of the file let go while nothing used it is read
  // back from the file, once for all of them.
  bool canRefillContent() const override;
  void refillContent() override;
  bool loadSource(const std::string &path) override;
  void prepareGpuResources();

  std::shared_ptr<PhMesh3dResource> getMesh(const std::string &id) const;
  std::shared_ptr<PhMaterial3dResource>
  getMaterial(const std::string &id) const;
  std::shared_ptr<PhTextureResource> getTexture(const std::string &id) const;
  std::shared_ptr<PhSkin3dResource> getSkin(const std::string &id) const;
  const Primitive *getPrimitive(const std::string &id) const;
  const Node *getNode(const std::string &id) const;
  // Where the node stands in a built model, as PhNode3d::findByPath takes it
  // from the model's root: empty for the root itself and for no such node.
  std::string getNodePath(const std::string &id) const;
  // The file the contents were read from; empty when they were not.
  const std::string &getSourcePath() const;

  const std::vector<MeshEntry> &getMeshes() const;
  const std::vector<MaterialEntry> &getMaterials() const;
  const std::vector<TextureEntry> &getTextures() const;
  const std::vector<CameraEntry> &getCameras() const;
  const std::vector<LightEntry> &getLights() const;
  const std::vector<SkinEntry> &getSkins() const;
  const std::vector<AnimationEntry> &getAnimations() const;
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

  void clearSceneContents();

  // What a format adds to a model built from this container
  // (PhScene3dArchive::instantiateContainer), once its meshes, skins and first
  // animation are on it: a VRM's humanoid, say. Nothing by default.
  virtual void finishInstance(PhNode3d &root) const;

protected:
  // The codec that reads `path`, for loading and for reading parts back: the
  // one its extension names. A format stored as another (a VRM is a glTF
  // binary) answers with that one.
  virtual Ph3dCodecInterface *codecFor(const std::string &path) const;
  // The material made of the file's material `index`, for a format with its
  // own (a VRM's MToon); null for the engine's PBR one. `textureOf` finds a
  // texture by its index in the file (Ph3dDecodeTexture::source). The file's
  // path is getSourcePath() by then.
  using TextureOf =
      std::function<std::shared_ptr<PhTextureResource>(int source)>;
  virtual std::shared_ptr<PhMaterial3dResource>
  createMaterial(size_t index, const Ph3dDecodeMaterial &decoded,
                 const TextureOf &textureOf);

  void onEnable() override;
  void onDisable() override;

  // Lookup-only aliases let format importers reuse one published resource for
  // repeated primitives without assigning multiple global ids to one object.
  bool addMeshAlias(const std::string &alias, const std::string &meshId);
  bool addMaterialAlias(const std::string &alias,
                        const std::string &materialId);

  // For subclasses that fill the container from a format the 3D codecs do not
  // cover (a plugin importer, say) instead of going through loadFromFile.
  void markSceneContentsLoaded();

private:
  bool applyDecodeResult(Ph3dDecodeResult &&result);
  // The file's nodes under `root`, and its skins and animations, which name
  // the nodes by path under it.
  void addHierarchy(Node root, const Ph3dDecodeResult &result);
};
