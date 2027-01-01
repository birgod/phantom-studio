#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "codec/image/PhPictureCompression.hpp"
#include "math/PhTransform.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/PhResourceContainer.hpp"

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

class PhAnimationClipResource;
class PhCollisionShapeResource;
class PhCopyPlaces3dResource;
class PhMaterial3dResource;
class PhMesh3dResource;
class PhMeshMotion3dResource;
class PhNode3d;
class PhPhysicsMaterialResource;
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
    Ph3dDecodeCamera camera; // what each node that has it gets one like
  };

  struct LightEntry {
    std::string id;
    std::string name;
    Ph3dDecodeLight light; // what each node that has it gets one like
  };

  struct SkinEntry {
    std::string id;
    std::string name;
    std::shared_ptr<PhSkin3dResource> skin;
  };

  struct PlacesEntry {
    std::string id;
    std::string name;
    std::shared_ptr<PhCopyPlaces3dResource> places;
  };

  struct MotionEntry {
    std::string id;
    std::string name;
    std::shared_ptr<PhMeshMotion3dResource> motion;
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
    // How its mesh moves by itself; empty for one that does not.
    std::string motionId;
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
    // Where the copies of its primitives stand; empty for one, at the node.
    std::string placesId;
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
                 Ph3dDecodeCamera camera);
  bool addLight(const std::string &id, const std::string &name,
                Ph3dDecodeLight light);
  bool addSkin(const std::string &id, const std::string &name,
               std::shared_ptr<PhSkin3dResource> skin);
  bool addPlaces(const std::string &id, const std::string &name,
                 std::shared_ptr<PhCopyPlaces3dResource> places);
  bool addMotion(const std::string &id, const std::string &name,
                 std::shared_ptr<PhMeshMotion3dResource> motion);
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
  void sourceMoved(const std::string &newPath) override;
  // Which of the versions the file offers of its parts are taken, by the names
  // variantSets() has; what is not named is as the file says. A loaded one is
  // read again: a part the file still has is the same resource as before, so
  // what shows it shows what it is now.
  //
  // What was built from it before keeps the nodes and the size it was built
  // with, here as with the two below; a PhModelComponent3d builds it anew.
  std::map<std::string, PhVariant> variants() const;
  void setVariants(std::map<std::string, PhVariant> variants);
  const std::vector<Ph3dDecodeVariantSet> &variantSets() const;
  // How large a model built from it stands, by what the file says: for a file
  // whose units are not metres, or not known. The meshes themselves stay as
  // they are.
  float scale() const;
  void setScale(float scale);
  // False for a format that says how large its things are and builds its own
  // nodes (a robot's), which scale() does not reach.
  virtual bool isScalable() const { return true; }
  // Whether a model built from it does without the empty nodes the file wraps
  // its own in (phFoldedModelNodes).
  bool foldEmptyNodes() const;
  void setFoldEmptyNodes(bool fold);
  // False also for a format that names its nodes by their places in the file
  // (a VRM's bones).
  virtual bool isFoldable() const { return isScalable(); }

  // Another whenever a model built from it would come out otherwise, but for
  // its scale(). From any thread.
  uint64_t contentsVersion() const;
  // Held by whoever reads the contents on another thread than the one they may
  // be changing on: a scene that builds a model while its file is read again.
  std::unique_lock<std::recursive_mutex> lockContents() const;

  // A mesh or an image of the file let go while nothing used it is read
  // back from the file, once for all of them.
  bool canRefillContent() const override;
  void refillContent() override;
  bool loadSource(const std::string &path) override;
  void prepareGpuResources();

  std::shared_ptr<PhMesh3dResource> findMesh(const std::string &id) const;
  std::shared_ptr<PhMaterial3dResource>
  findMaterial(const std::string &id) const;
  std::shared_ptr<PhTextureResource> findTexture(const std::string &id) const;
  std::shared_ptr<PhSkin3dResource> findSkin(const std::string &id) const;
  std::shared_ptr<PhCopyPlaces3dResource>
  findPlaces(const std::string &id) const;
  std::shared_ptr<PhMeshMotion3dResource>
  findMotion(const std::string &id) const;
  const Primitive *findPrimitive(const std::string &id) const;
  const Node *findNode(const std::string &id) const;
  const CameraEntry *findCamera(const std::string &id) const;
  const LightEntry *findLight(const std::string &id) const;
  // Where the node stands in a built model, as PhNode3d::findByPath takes it
  // from the model's root: empty for the root itself and for no such node.
  std::string getNodePath(const std::string &id) const;
  // The file the contents were read from; empty when they were not.
  const std::string &sourcePath() const;

  const std::vector<MeshEntry> &meshes() const;
  const std::vector<MaterialEntry> &materials() const;
  const std::vector<TextureEntry> &textures() const;
  const std::vector<CameraEntry> &cameras() const;
  const std::vector<LightEntry> &lights() const;
  const std::vector<SkinEntry> &skins() const;
  const std::vector<PlacesEntry> &places() const;
  const std::vector<MotionEntry> &motions() const;
  const std::vector<AnimationEntry> &animations() const;
  const std::vector<Primitive> &primitives() const;
  const std::vector<Node> &nodes() const;

  // How the file has its nodes move and meet, each named by its index in what
  // was read, and the resources its shapes and surfaces are, by theirs there.
  const Ph3dDecodePhysics &physics() const;
  static std::string nodeIdOf(int index);
  std::shared_ptr<PhCollisionShapeResource> collisionShape(int index) const;
  std::shared_ptr<PhPhysicsMaterialResource> collisionSurface(int index) const;

  size_t meshCount() const;
  size_t materialCount() const;
  size_t textureCount() const;
  size_t cameraCount() const;
  size_t lightCount() const;
  size_t primitiveCount() const;
  size_t nodeCount() const;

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
  // own (a VRM's MToon); null for the engine's PBR one. It is published as
  // `id` ("materials/..."): the one it had before the file was read again is
  // part<T>("mat:" + id). `textureOf` finds a texture by its index in the file
  // (Ph3dDecodeTexture::source). The file's path is sourcePath() by then.
  using TextureOf =
      std::function<std::shared_ptr<PhTextureResource>(int source)>;
  virtual std::shared_ptr<PhMaterial3dResource>
  createMaterial(size_t index, const std::string &id,
                 const Ph3dDecodeMaterial &decoded, const TextureOf &textureOf);

  // The part that was published under `id` before the file was read again, to
  // take what it is now: what shows it goes on showing it. A new one when there
  // was none of that type.
  template <typename T> std::shared_ptr<T> part(const std::string &id) const {
    if (auto before = std::dynamic_pointer_cast<T>(partBefore(id)))
      return before;
    return std::make_shared<T>();
  }

  // The file is read again, the parts and their edits staying what they were.
  // One that cannot be read leaves the contents as they are.
  void onReload() override;
  void onEnable() override;
  void onDisable() override;

  // Lookup-only aliases let format importers reuse one published resource for
  // repeated primitives without assigning multiple global ids to one object.
  bool addMeshAlias(const std::string &alias, const std::string &meshId);
  bool addMaterialAlias(const std::string &alias,
                        const std::string &materialId);

  // For subclasses that fill the container from a format the 3D codecs do not
  // cover (a plugin importer, say) instead of going through loadFromFile. Its
  // loadSource() says first where it reads from: a reload calls it again, and
  // its parts are then new ones, which what was built before does not show.
  void setOwnSource(const std::string &path);
  void markSceneContentsLoaded();

private:
  bool applyDecodeResult(Ph3dDecodeResult &&result);
  bool decode(const std::string &path, Ph3dDecodeResult &result) const;
  // What decode() tells the codec of what was chosen.
  Ph3dDecodeParams decodeParams() const;
  // As what each picture of the file is to be compressed, if at all.
  std::vector<std::optional<PhPictureUse>>
  compressedUses(const Ph3dDecodeResult &result) const;
  void makeMipmapsOfColors(Ph3dDecodeResult &result) const;
  // Whether the texture of that name is to have them, as far as is known.
  bool hasMipmaps(const std::string &name) const;
  // Reads the file again, for its parts to take what they are now.
  bool readAgain();
  // `change`, with what was changed on the parts by hand on them again after.
  void changeContents(const std::function<void()> &change);
  std::shared_ptr<PhResource> partBefore(const std::string &id) const;
  // The file's nodes under `root`, and its skins and animations, which name
  // the nodes by path under it.
  void addHierarchy(Node root, const Ph3dDecodeResult &result);
  void addPhysics(Ph3dDecodePhysics &&physics);
};
