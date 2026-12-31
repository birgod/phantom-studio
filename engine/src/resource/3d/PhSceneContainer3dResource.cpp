#include "resource/3d/PhSceneContainer3dResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "asset/PhAssetServer.hpp"
#include "asset/PhAssetTypeDesc.hpp"
#include "codec/3d/PhCookedModel.hpp"
#include "codec/3d/PhModelOpacity.hpp"
#include "codec/3d/PhModelPictures.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhFingerprint.hpp"
#include "core/PhImage.hpp"
#include "core/PhLog.hpp"
#include "core/PhSideBySide.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/3d/PhCollisionShapeResource.hpp"
#include "resource/3d/PhCopyPlaces3dResource.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhPhysicsMaterialResource.hpp"
#include "resource/3d/PhSkin3dResource.hpp"
#include "resource/3d/PhUnlitMaterial3dResource.hpp"
#include "resource/PhPictureCompressor.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/animation/PhAnimationClipResource.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <set>
#include <string_view>
#include <unordered_map>

struct PhSceneContainer3dResource::Impl {
  std::vector<MeshEntry> meshes;
  std::vector<MaterialEntry> materials;
  std::vector<TextureEntry> textures;
  std::unordered_map<std::string, std::shared_ptr<PhMesh3dResource>> meshById;
  std::unordered_map<std::string, std::shared_ptr<PhMaterial3dResource>>
      materialById;
  std::unordered_map<std::string, std::shared_ptr<PhTextureResource>>
      textureById;
  std::vector<CameraEntry> cameras;
  std::vector<LightEntry> lights;
  std::vector<SkinEntry> skins;
  std::vector<PlacesEntry> places;
  std::vector<AnimationEntry> animations;
  std::vector<Primitive> primitives;
  std::vector<Node> nodes;
  Ph3dDecodePhysics physics;
  std::vector<std::shared_ptr<PhCollisionShapeResource>> shapes;
  std::vector<std::shared_ptr<PhPhysicsMaterialResource>> surfaces;
  bool loaded = false;
  bool gpuReady = false;
  // The file read last: what a mesh or an image let go is read back from.
  std::string sourcePath;
  // The file it is of, read or not: what a reload reads.
  std::string givenPath;
  // A format of its own reads it (setOwnSource).
  bool ownSource = false;
  // Whoever changes what a model is built from, or reads it to build one. Taken
  // before the one below; the same thread may hold it already.
  mutable std::recursive_mutex contentsMutex;
  std::atomic<uint64_t> contentsVersion{0};
  // One read of the file at a time, however many let-go parts ask at once.
  std::mutex refillMutex;
  std::map<std::string, PhVariant> variants;
  std::vector<Ph3dDecodeVariantSet> variantSets;
  float scale = 1.0f;
  bool foldEmptyNodes = false;
  // Every part there has been, by the id it is published under: one a variant
  // leaves out is itself again when it comes back.
  std::unordered_map<std::string, std::shared_ptr<PhResource>> parts;
};

namespace {

// A colour a file gives as light, as an unlit material and the vertex colours
// of what wears one are given: as it is seen.
PhColor asSeen(const PhColor &light) {
  const auto seen = [](float value) {
    return std::pow(std::max(value, 0.0f), 1.0f / 2.2f);
  };
  return PhColor(seen(light.r), seen(light.g), seen(light.b), light.a);
}

// A primitive's geometry as the engine holds it. What is `unlit` has its
// colours as seen, and its one map lies as its coordinates say.
std::shared_ptr<PhMesh3d> meshFromDecoded(const Ph3dDecodeMesh &decoded,
                                          const Ph3dDecodeMaterial &worn,
                                          bool unlit) {
  PhUvPlacement placement = worn.placement;
  if (const auto own = std::ranges::find(
          worn.mapPlacements, PhPbrMap::BaseColor, &PhMapPlacement::map);
      own != worn.mapPlacements.end())
    placement = own->placement;
  const bool lines = decoded.topology == Ph3dDecodeTopology::Lines;
  auto meshData = std::make_shared<PhMesh3d>();
  meshData->setTopology(lines ? PhMesh3d::Topology::Lines
                              : PhMesh3d::Topology::Triangles);
  uint32_t vertexCount = static_cast<uint32_t>(decoded.vertices.size());
  // Both have the same in the same order.
  using From = Ph3dDecodeVertex;
  using To = PhMesh3d::Vertex;
  static_assert(sizeof(From) == sizeof(To) &&
                offsetof(From, position) == offsetof(To, position) &&
                offsetof(From, normal) == offsetof(To, normal) &&
                offsetof(From, color) == offsetof(To, color) &&
                offsetof(From, texCoord) == offsetof(To, texCoord));
  PhByteArray vertexData(
      reinterpret_cast<const uint8_t *>(decoded.vertices.data()),
      vertexCount * sizeof(To));
  if (unlit) {
    const bool second =
        placement.uvSet == 1 && decoded.secondTexCoords.size() == vertexCount;
    for (uint32_t i = 0; i < vertexCount; ++i) {
      uint8_t *const vertex = vertexData.data() + i * sizeof(To);
      const PhColor color = asSeen(decoded.vertices[i].color);
      std::memcpy(vertex + offsetof(To, color), &color, sizeof(color));
      const PhVector2f uv = placement.at(second ? decoded.secondTexCoords[i]
                                                : decoded.vertices[i].texCoord);
      std::memcpy(vertex + offsetof(To, texCoord), &uv, sizeof(uv));
    }
  }
  meshData->setVertexData(std::move(vertexData), vertexCount);
  if (decoded.secondTexCoords.size() == vertexCount)
    meshData->setSecondTexCoords(decoded.secondTexCoords);
  if (decoded.joints.size() == vertexCount &&
      decoded.weights.size() == vertexCount) {
    std::vector<PhMesh3d::Influence> influences(vertexCount);
    for (uint32_t i = 0; i < vertexCount; ++i)
      influences[i] = {decoded.joints[i], decoded.weights[i]};
    meshData->setInfluences(std::move(influences));
  }
  std::vector<PhMesh3d::MorphTarget> targets;
  for (const auto &target : decoded.morphTargets)
    if (target.positions.size() == vertexCount)
      targets.push_back({target.name, target.positions,
                         target.normals.size() == vertexCount
                             ? target.normals
                             : std::vector<PhVector3f>{},
                         target.weight});
  meshData->setMorphTargets(std::move(targets));

  uint32_t indexCount = static_cast<uint32_t>(decoded.indices.size());
  if (indexCount > 0) {
    PhByteArray indexData(
        reinterpret_cast<const uint8_t *>(decoded.indices.data()),
        indexCount * sizeof(uint32_t));
    meshData->setIndexData(std::move(indexData), indexCount);
  }

  return meshData;
}

// Gives meshes their geometry, the same one to all that are of the same: a file
// can hold each tree of a wood as a mesh of its own.
class SharedShapes {
public:
  void give(PhMesh3dResource &to, std::shared_ptr<PhMesh3d> mesh) {
    const PhByteArray &bytes = mesh->vertexData();
    PhFingerprint print;
    print.add(bytes.data(), bytes.size());
    const uint64_t key = print.value();
    for (auto [it, end] = _given.equal_range(key); it != end; ++it)
      if (it->second->mesh()->isSameAs(*mesh)) {
        to.shareMeshFromOwner(*it->second);
        return;
      }
    to.setMeshFromOwner(std::move(mesh));
    _given.emplace(key, &to);
  }

private:
  std::unordered_multimap<uint64_t, const PhMesh3dResource *> _given;
};

// The file's pixels, taken over, as an engine image. Returns null for a channel
// count the engine has no format for, which is the one thing that can go wrong
// here.
std::shared_ptr<PhImage> toImage(Ph3dDecodeTexture &texture) {
  if (texture.picture)
    return texture.picture;
  return phTakePixels(texture);
}

// In an exported project a model is under the name its file had, read already.
bool isCooked(const std::string &path) {
  PhFile file(path);
  std::array<uint8_t, 8> header{};
  return file.open(PhFile::ReadOnly) &&
         phIsCookedModel(header.data(),
                         file.read(header.data(), header.size()));
}

bool readCooked(const std::string &path, Ph3dDecodeResult &result) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly))
    return false;
  const auto bytes = file.readAllBytes();
  return phReadCookedModel(bytes.data(), bytes.size(), result);
}

} // namespace

PhSceneContainer3dResource::PhSceneContainer3dResource()
    : _impl(std::make_unique<Impl>()) {}

PhSceneContainer3dResource::~PhSceneContainer3dResource() = default;

bool PhSceneContainer3dResource::addMesh(
    const std::string &id, const std::string &name,
    std::shared_ptr<PhMesh3dResource> mesh) {
  if (id.empty() || !mesh) {
    return false;
  }
  _impl->meshes.push_back({id, name, mesh});
  _impl->meshById[id] = mesh;
  addResource("mesh:" + id, name, "Mesh3dResource", mesh);
  return true;
}

bool PhSceneContainer3dResource::addMaterial(
    const std::string &id, const std::string &name,
    std::shared_ptr<PhMaterial3dResource> material) {
  if (id.empty() || !material) {
    return false;
  }
  const std::string typeName = material->typeInfo()->name();
  _impl->materials.push_back({id, name, material});
  _impl->materialById[id] = material;
  addResource("mat:" + id, name, typeName, std::move(material));
  return true;
}

bool PhSceneContainer3dResource::addTexture(
    const std::string &id, const std::string &name,
    std::shared_ptr<PhTextureResource> texture) {
  if (id.empty() || !texture) {
    return false;
  }
  _impl->textures.push_back({id, name, texture});
  _impl->textureById[id] = texture;
  addResource("tex:" + id, name, "TextureResource", texture);
  return true;
}

bool PhSceneContainer3dResource::addCamera(const std::string &id,
                                           const std::string &name,
                                           Ph3dDecodeCamera camera) {
  if (id.empty()) {
    return false;
  }
  _impl->cameras.push_back({id, name, std::move(camera)});
  markDirty();
  incrementVersion();
  return true;
}

bool PhSceneContainer3dResource::addLight(const std::string &id,
                                          const std::string &name,
                                          Ph3dDecodeLight light) {
  if (id.empty()) {
    return false;
  }
  _impl->lights.push_back({id, name, std::move(light)});
  markDirty();
  incrementVersion();
  return true;
}

bool PhSceneContainer3dResource::addPrimitive(Primitive primitive) {
  if (primitive.id.empty() || primitive.meshId.empty()) {
    return false;
  }
  _impl->primitives.push_back(std::move(primitive));
  markDirty();
  incrementVersion();
  return true;
}

bool PhSceneContainer3dResource::addSkin(
    const std::string &id, const std::string &name,
    std::shared_ptr<PhSkin3dResource> skin) {
  if (id.empty() || !skin)
    return false;
  _impl->skins.push_back({id, name, skin});
  addResource("skin:" + id, name, "Skin3dResource", std::move(skin));
  return true;
}

bool PhSceneContainer3dResource::addAnimation(
    const std::string &id, const std::string &name,
    std::shared_ptr<PhAnimationClipResource> clip) {
  if (id.empty() || !clip)
    return false;
  _impl->animations.push_back({id, name, clip});
  addResource("anim:" + id, name, "AnimationClipResource", std::move(clip));
  return true;
}

bool PhSceneContainer3dResource::addPlaces(
    const std::string &id, const std::string &name,
    std::shared_ptr<PhCopyPlaces3dResource> places) {
  if (id.empty() || !places)
    return false;
  _impl->places.push_back({id, name, places});
  addResource("places:" + id, name, "CopyPlaces3dResource", std::move(places));
  return true;
}

std::shared_ptr<PhCopyPlaces3dResource>
PhSceneContainer3dResource::findPlaces(const std::string &id) const {
  const auto it = std::ranges::find(_impl->places, id, &PlacesEntry::id);
  return it == _impl->places.end() ? nullptr : it->places;
}

const std::vector<PhSceneContainer3dResource::PlacesEntry> &
PhSceneContainer3dResource::places() const {
  return _impl->places;
}

std::shared_ptr<PhSkin3dResource>
PhSceneContainer3dResource::findSkin(const std::string &id) const {
  for (const auto &entry : _impl->skins)
    if (entry.id == id)
      return entry.skin;
  return nullptr;
}

const std::vector<PhSceneContainer3dResource::SkinEntry> &
PhSceneContainer3dResource::skins() const {
  return _impl->skins;
}

const std::vector<PhSceneContainer3dResource::AnimationEntry> &
PhSceneContainer3dResource::animations() const {
  return _impl->animations;
}

bool PhSceneContainer3dResource::addNode(Node node) {
  if (node.id.empty()) {
    return false;
  }
  _impl->nodes.push_back(std::move(node));
  markDirty();
  incrementVersion();
  return true;
}

std::shared_ptr<PhSceneContainer3dResource>
PhSceneContainer3dResource::createFor(const std::string &path) {
  const std::string type = PhAssetTypes::typeForFile(path);
  if (PhTypeRegistry::isDerivedFrom(type, "SceneContainer3dResource"))
    if (PhTypeInfo *info = PhTypeRegistry::findType(type))
      if (PhCreateResult made = info->tryCreate(); made.success)
        if (auto container =
                std::dynamic_pointer_cast<PhSceneContainer3dResource>(
                    std::static_pointer_cast<PhResource>(
                        made.value.objectRef())))
          return container;
  return std::make_shared<PhSceneContainer3dResource>();
}

bool PhSceneContainer3dResource::loadFromFile(const std::string &filepath) {
  _impl->givenPath = filepath;
  _impl->ownSource = false;
  if (!codecFor(filepath) && !isCooked(filepath)) {
    const std::string extension =
        PhFilePath::toUtf8(PhFilePath::fromUtf8(filepath).extension());
    // Nothing downstream looks like a failure: the container publishes no
    // meshes, so the asset browser expands it to nothing and the mesh picker
    // offers nothing. This is the only place that knows why, and formats come
    // and go with plugins -- an extension read yesterday can be unread today.
    PH_LOG_ERROR("PhSceneContainer3dResource: no 3D codec reads '{}', so '{}' "
                 "holds nothing -- the plugin that reads it may be turned off "
                 "or held back",
                 extension, filepath);
    return false;
  }

  Ph3dDecodeResult result;
  if (!decode(filepath, result)) {
    return false;
  }

  const auto contents = lockContents();
  const std::lock_guard lock(_impl->refillMutex);
  ++_impl->contentsVersion;
  // Before the contents are made: a format's own materials read the file.
  _impl->sourcePath = filepath;
  _impl->parts.clear();
  if (applyDecodeResult(std::move(result)))
    return true;
  _impl->sourcePath.clear();
  return false;
}

bool PhSceneContainer3dResource::decode(const std::string &path,
                                        Ph3dDecodeResult &result) const {
  if (isCooked(path))
    return readCooked(path, result);
  auto *codec = codecFor(path);
  Ph3dDecodeParams params;
  if (!_impl->variants.empty())
    params.emplace("variants",
                   PhVariant(std::make_shared<std::map<std::string, PhVariant>>(
                       _impl->variants)));
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  const bool compresses =
      resources && resources->pictureCompressor().isEnabled();
  if (compresses)
    params.emplace("encodedPictures", PhVariant(true));
  if (!codec || !codec->decode(path, result, params))
    return false;
  phSettleModelOpacity(result);
  if (compresses)
    resources->pictureCompressor().prepare(result, compressedUses(result));
  makeMipmapsOfColors(result);
  return true;
}

// The GPU averages what a picture's numbers say, not the light they stand for,
// and what nobody is to see as much as the rest. Leaves that lie on black, as
// most do, would turn dark from afar.
void PhSceneContainer3dResource::makeMipmapsOfColors(
    Ph3dDecodeResult &result) const {
  const auto uses = phModelPictureUses(result);
  const auto names = ph3dPartNames(result.textures);
  std::vector<size_t> colors;
  for (size_t i = 0; i < result.textures.size(); ++i)
    if ((uses[i] == PhPictureUse::Color || uses[i] == PhPictureUse::Cutout) &&
        result.textures[i].minFilter == PhTextureFilter::Linear &&
        hasMipmaps(names[i]))
      colors.push_back(i);
  phSideBySide(colors.size(), [&](size_t i) {
    Ph3dDecodeTexture &texture = result.textures[colors[i]];
    if (!texture.picture)
      texture.picture = phTakePixels(texture);
    if (texture.picture && texture.picture->mipmaps().empty())
      phMakeMipmaps(*texture.picture, *uses[colors[i]]);
  });
}

bool PhSceneContainer3dResource::hasMipmaps(const std::string &name) const {
  const auto image = std::dynamic_pointer_cast<PhImageTextureResource>(
      findTexture("textures/" + name));
  return !image || image->mipmaps();
}

std::vector<std::optional<PhPictureUse>>
PhSceneContainer3dResource::compressedUses(
    const Ph3dDecodeResult &result) const {
  auto uses = phModelPictureUses(result);
  const auto names = ph3dPartNames(result.textures);
  for (size_t i = 0; i < uses.size(); ++i) {
    // To be seen pixel by pixel.
    if (result.textures[i].minFilter == PhTextureFilter::Nearest ||
        result.textures[i].magFilter == PhTextureFilter::Nearest ||
        !hasMipmaps(names[i])) // a compressed one always has them
      uses[i].reset();
    // What was chosen on the one there is.
    const auto image = std::dynamic_pointer_cast<PhImageTextureResource>(
        findTexture("textures/" + names[i]));
    switch (image ? image->compression() : PhTextureCompression::Auto) {
    case PhTextureCompression::Auto:
      break;
    case PhTextureCompression::None:
      uses[i].reset();
      break;
    case PhTextureCompression::Color:
      uses[i] = PhPictureUse::Color;
      break;
    case PhTextureCompression::Normal:
      uses[i] = PhPictureUse::Normal;
      break;
    case PhTextureCompression::Data:
      uses[i] = PhPictureUse::Data;
      break;
    }
  }
  return uses;
}

std::map<std::string, PhVariant> PhSceneContainer3dResource::variants() const {
  return _impl->variants;
}

const std::vector<Ph3dDecodeVariantSet> &
PhSceneContainer3dResource::variantSets() const {
  return _impl->variantSets;
}

float PhSceneContainer3dResource::scale() const { return _impl->scale; }

void PhSceneContainer3dResource::setScale(float scale) {
  if (!std::isfinite(scale) || scale <= 0.0f || scale == _impl->scale)
    return;
  _impl->scale = scale;
  notifyPropertyChanged("scale");
}

bool PhSceneContainer3dResource::foldEmptyNodes() const {
  return _impl->foldEmptyNodes;
}

void PhSceneContainer3dResource::setFoldEmptyNodes(bool fold) {
  if (fold == _impl->foldEmptyNodes)
    return;
  _impl->foldEmptyNodes = fold;
  ++_impl->contentsVersion;
  notifyPropertyChanged("foldEmptyNodes");
}

void PhSceneContainer3dResource::setVariants(
    std::map<std::string, PhVariant> variants) {
  if (_impl->variants == variants)
    return;
  _impl->variants = std::move(variants);
  if (_impl->loaded && !_impl->sourcePath.empty())
    readAgain();
  notifyPropertyChanged("variants");
  notifyPropertyChanged("variantSets");
}

bool PhSceneContainer3dResource::readAgain() {
  Ph3dDecodeResult result;
  if (!decode(_impl->givenPath, result)) {
    PH_LOG_ERROR("PhSceneContainer3dResource: could not read '{}' again; it "
                 "stays as it was",
                 _impl->givenPath);
    return false;
  }
  changeContents([&] {
    const std::lock_guard lock(_impl->refillMutex);
    for (const Entry &entry : resourceEntries())
      _impl->parts[entry.id] = entry.resource;
    _impl->sourcePath = _impl->givenPath;
    applyDecodeResult(std::move(result));
  });
  return true;
}

void PhSceneContainer3dResource::changeContents(
    const std::function<void()> &change) {
  const auto changeAlone = [&] {
    const auto contents = lockContents();
    ++_impl->contentsVersion;
    change();
  };
  if (auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>())
    assets->changeParts(*this, changeAlone);
  else
    changeAlone();
}

uint64_t PhSceneContainer3dResource::contentsVersion() const {
  return _impl->contentsVersion;
}

std::unique_lock<std::recursive_mutex>
PhSceneContainer3dResource::lockContents() const {
  return std::unique_lock(_impl->contentsMutex);
}

void PhSceneContainer3dResource::onReload() {
  if (_impl->givenPath.empty())
    return;
  if (_impl->ownSource)
    changeContents([this] { loadSource(std::string(_impl->givenPath)); });
  else if (!readAgain())
    return;
  notifyPropertyChanged("variantSets");
}

void PhSceneContainer3dResource::sourceMoved(const std::string &newPath) {
  const std::lock_guard lock(_impl->refillMutex);
  _impl->givenPath = newPath;
  if (!_impl->sourcePath.empty())
    _impl->sourcePath = newPath;
}

void PhSceneContainer3dResource::setOwnSource(const std::string &path) {
  _impl->givenPath = path;
  _impl->ownSource = true;
}

bool PhSceneContainer3dResource::canRefillContent() const {
  return !_impl->sourcePath.empty();
}

void PhSceneContainer3dResource::refillContent() {
  const std::lock_guard lock(_impl->refillMutex);
  // By id: the file may have changed since, and its parts moved.
  std::unordered_map<std::string, PhImageTextureResource *> images;
  for (const auto &entry : _impl->textures)
    if (auto *image =
            dynamic_cast<PhImageTextureResource *>(entry.texture.get());
        image && image->needsOwnerContent())
      images.emplace(entry.id, image);
  std::unordered_map<std::string, PhMesh3dResource *> meshes;
  for (const auto &entry : _impl->meshes)
    if (entry.mesh && entry.mesh->needsOwnerContent())
      meshes.emplace(entry.id, entry.mesh.get());
  // Put back already, by a part that asked first.
  if (images.empty() && meshes.empty())
    return;

  Ph3dDecodeResult result;
  if (!decode(_impl->sourcePath, result)) {
    PH_LOG_ERROR("PhSceneContainer3dResource: could not read '{}' again for "
                 "the parts of it that were let go",
                 _impl->sourcePath);
    return;
  }
  const auto textureNames = ph3dPartNames(result.textures);
  for (size_t i = 0; i < result.textures.size(); ++i)
    if (const auto it = images.find("textures/" + textureNames[i]);
        it != images.end())
      it->second->setImageFromOwner(toImage(result.textures[i]));
  const auto primitiveNames = ph3dPartNames(result.primitives);
  SharedShapes shapes;
  for (size_t i = 0; i < result.primitives.size(); ++i) {
    const std::string meshId = "meshes/" + primitiveNames[i];
    const auto it = meshes.find(meshId);
    if (it == meshes.end())
      continue;
    const int material = result.primitives[i].material;
    const auto drawn =
        std::ranges::find(_impl->primitives, meshId, &Primitive::meshId);
    const bool unlit = drawn != _impl->primitives.end() &&
                       std::dynamic_pointer_cast<PhUnlitMaterial3dResource>(
                           findMaterial(drawn->materialId));
    static const Ph3dDecodeMaterial kNone;
    shapes.give(*it->second,
                meshFromDecoded(result.primitives[i].mesh,
                                result.materials.empty() || material < 0
                                    ? kNone
                                    : result.materials.at(material),
                                unlit));
  }
}

void PhSceneContainer3dResource::prepareGpuResources() {
  if (!_impl->loaded || _impl->gpuReady) {
    return;
  }

  for (auto &meshEntry : _impl->meshes) {
    if (meshEntry.mesh) {
      meshEntry.mesh->prepareGpuResources();
    }
  }
  for (auto &textureEntry : _impl->textures) {
    if (textureEntry.texture) {
      textureEntry.texture->prepareGpuResources();
    }
  }

  _impl->gpuReady = true;
  clearDirty();
  incrementVersion();
}

std::shared_ptr<PhMesh3dResource>
PhSceneContainer3dResource::findMesh(const std::string &id) const {
  const auto it = _impl->meshById.find(id);
  return it == _impl->meshById.end() ? nullptr : it->second;
}

std::shared_ptr<PhMaterial3dResource>
PhSceneContainer3dResource::findMaterial(const std::string &id) const {
  const auto it = _impl->materialById.find(id);
  return it == _impl->materialById.end() ? nullptr : it->second;
}

std::shared_ptr<PhTextureResource>
PhSceneContainer3dResource::findTexture(const std::string &id) const {
  const auto it = _impl->textureById.find(id);
  return it == _impl->textureById.end() ? nullptr : it->second;
}

bool PhSceneContainer3dResource::addMeshAlias(const std::string &alias,
                                              const std::string &meshId) {
  if (alias.empty() || _impl->meshById.contains(alias))
    return false;
  const auto mesh = _impl->meshById.find(meshId);
  if (mesh == _impl->meshById.end())
    return false;
  _impl->meshById.emplace(alias, mesh->second);
  return true;
}

bool PhSceneContainer3dResource::addMaterialAlias(
    const std::string &alias, const std::string &materialId) {
  if (alias.empty() || _impl->materialById.contains(alias))
    return false;
  const auto material = _impl->materialById.find(materialId);
  if (material == _impl->materialById.end())
    return false;
  _impl->materialById.emplace(alias, material->second);
  return true;
}

const PhSceneContainer3dResource::Primitive *
PhSceneContainer3dResource::findPrimitive(const std::string &id) const {
  for (const auto &primitive : _impl->primitives) {
    if (primitive.id == id) {
      return &primitive;
    }
  }
  return nullptr;
}

const PhSceneContainer3dResource::Node *
PhSceneContainer3dResource::findNode(const std::string &id) const {
  for (const auto &node : _impl->nodes) {
    if (node.id == id) {
      return &node;
    }
  }
  return nullptr;
}

const PhSceneContainer3dResource::CameraEntry *
PhSceneContainer3dResource::findCamera(const std::string &id) const {
  const auto it = std::ranges::find(_impl->cameras, id, &CameraEntry::id);
  return it == _impl->cameras.end() ? nullptr : &*it;
}

const PhSceneContainer3dResource::LightEntry *
PhSceneContainer3dResource::findLight(const std::string &id) const {
  const auto it = std::ranges::find(_impl->lights, id, &LightEntry::id);
  return it == _impl->lights.end() ? nullptr : &*it;
}

std::string
PhSceneContainer3dResource::getNodePath(const std::string &id) const {
  std::unordered_map<std::string, const Node *> parents;
  for (const auto &node : _impl->nodes)
    for (const auto &child : node.childIds)
      parents.emplace(child, &node);
  const Node *node = findNode(id);
  if (!node)
    return {};
  // Several roots are built under a wrapper (instantiateContainer), so their
  // names are part of the path; a single root is the model's root itself.
  const bool wrapped = std::ranges::count_if(_impl->nodes, [&](const Node &n) {
                         return !parents.contains(n.id);
                       }) > 1;
  std::string path;
  for (const Node *at = node; at;) {
    const auto up = parents.find(at->id);
    const bool root = up == parents.end();
    if (root && !wrapped)
      break;
    path = path.empty() ? at->name : at->name + "/" + path;
    at = root ? nullptr : up->second;
  }
  return path;
}

const std::string &PhSceneContainer3dResource::sourcePath() const {
  return _impl->sourcePath;
}

void PhSceneContainer3dResource::finishInstance(PhNode3d & /*root*/) const {}

std::shared_ptr<PhMaterial3dResource>
PhSceneContainer3dResource::createMaterial(
    size_t /*index*/, const std::string & /*id*/,
    const Ph3dDecodeMaterial & /*decoded*/, const TextureOf & /*textureOf*/) {
  return nullptr;
}

Ph3dCodecInterface *
PhSceneContainer3dResource::codecFor(const std::string &path) const {
  return Ph3dCodecForExtension(
      PhFilePath::toUtf8(PhFilePath::fromUtf8(path).extension()));
}

const std::vector<PhSceneContainer3dResource::MeshEntry> &
PhSceneContainer3dResource::meshes() const {
  return _impl->meshes;
}

const std::vector<PhSceneContainer3dResource::MaterialEntry> &
PhSceneContainer3dResource::materials() const {
  return _impl->materials;
}

const std::vector<PhSceneContainer3dResource::TextureEntry> &
PhSceneContainer3dResource::textures() const {
  return _impl->textures;
}

const std::vector<PhSceneContainer3dResource::CameraEntry> &
PhSceneContainer3dResource::cameras() const {
  return _impl->cameras;
}

const std::vector<PhSceneContainer3dResource::LightEntry> &
PhSceneContainer3dResource::lights() const {
  return _impl->lights;
}

const std::vector<PhSceneContainer3dResource::Primitive> &
PhSceneContainer3dResource::primitives() const {
  return _impl->primitives;
}

const std::vector<PhSceneContainer3dResource::Node> &
PhSceneContainer3dResource::nodes() const {
  return _impl->nodes;
}

size_t PhSceneContainer3dResource::meshCount() const {
  return _impl->meshes.size();
}

size_t PhSceneContainer3dResource::materialCount() const {
  return _impl->materials.size();
}

size_t PhSceneContainer3dResource::textureCount() const {
  return _impl->textures.size();
}

size_t PhSceneContainer3dResource::cameraCount() const {
  return _impl->cameras.size();
}

size_t PhSceneContainer3dResource::lightCount() const {
  return _impl->lights.size();
}

size_t PhSceneContainer3dResource::primitiveCount() const {
  return _impl->primitives.size();
}

size_t PhSceneContainer3dResource::nodeCount() const {
  return _impl->nodes.size();
}

bool PhSceneContainer3dResource::isLoaded() const { return _impl->loaded; }

bool PhSceneContainer3dResource::isGpuReady() const { return _impl->gpuReady; }

void PhSceneContainer3dResource::clearSceneContents() {
  _impl->meshes.clear();
  _impl->materials.clear();
  _impl->textures.clear();
  _impl->meshById.clear();
  _impl->materialById.clear();
  _impl->textureById.clear();
  _impl->cameras.clear();
  _impl->lights.clear();
  _impl->skins.clear();
  _impl->places.clear();
  _impl->animations.clear();
  _impl->primitives.clear();
  _impl->nodes.clear();
  _impl->physics = {};
  _impl->shapes.clear();
  _impl->surfaces.clear();
  _impl->variantSets.clear();
  _impl->loaded = false;
  incrementVersion();
  _impl->gpuReady = false;
  clearResources();
}

void PhSceneContainer3dResource::onEnable() {
  if (isDirty() && _impl->loaded) {
    prepareGpuResources();
  }
}

void PhSceneContainer3dResource::onDisable() {}

std::shared_ptr<PhResource>
PhSceneContainer3dResource::partBefore(const std::string &id) const {
  const auto it = _impl->parts.find(id);
  return it == _impl->parts.end() ? nullptr : it->second;
}

bool PhSceneContainer3dResource::applyDecodeResult(Ph3dDecodeResult &&result) {
  clearSceneContents();
  _impl->variantSets = std::move(result.variantSets);

  const auto textureNames = ph3dPartNames(result.textures);
  const auto materialNames = ph3dPartNames(result.materials);
  const auto primitiveNames = ph3dPartNames(result.primitives);

  // The file's textures and materials, published once each. They are shared
  // tables in the decode result for exactly this reason: a texture used by
  // twenty primitives is one asset, not twenty copies of one image.
  std::vector<std::shared_ptr<PhTextureResource>> textures(
      result.textures.size());
  for (size_t i = 0; i < result.textures.size(); ++i) {
    auto image = toImage(result.textures[i]);
    if (!image)
      continue;
    const auto &source = result.textures[i];
    const std::string index = std::to_string(i);
    const std::string textureId = "textures/" + textureNames[i];
    auto texture = part<PhImageTextureResource>("tex:" + textureId);
    texture->setWrapU(source.wrapU);
    texture->setWrapV(source.wrapV);
    texture->setMinFilter(source.minFilter);
    texture->setMagFilter(source.magFilter);
    // Seen from afar as it is near, a picture is read all over for each of the
    // few pixels it covers: it shimmers, and most of a frame can go there.
    texture->setMipmaps(source.minFilter == PhTextureFilter::Linear);
    texture->setImageFromOwner(image);
    const std::string name = result.textures[i].name.empty()
                                 ? "Texture " + index
                                 : result.textures[i].name;
    addTexture(textureId, name, texture);
    textures[i] = texture;
  }

  const TextureOf textureOf = [&](int source) {
    for (size_t i = 0; i < textures.size(); ++i)
      if (textures[i] && result.textures[i].source == source)
        return textures[i];
    return std::shared_ptr<PhTextureResource>();
  };

  auto mapAt = [&textures](int index) -> PhRef<PhTextureResource> {
    if (index < 0 || index >= static_cast<int>(textures.size()) ||
        !textures[index])
      return {};
    return PhRef<PhTextureResource>(textures[index]);
  };

  const auto wearUnlit = [&](PhUnlitMaterial3dResource &material,
                             const Ph3dDecodeMaterial &src) {
    material.setBaseColor(asSeen(src.baseColor));
    material.setBaseColorMap(mapAt(src.baseColorMap));
    material.setTransparent(src.transparent);
    material.setAlphaCutoff(src.alphaCutoff);
  };

  std::vector<std::string> materialIds(result.materials.size());
  for (size_t i = 0; i < result.materials.size(); ++i) {
    const auto &src = result.materials[i];
    const std::string index = std::to_string(i);
    materialIds[i] = "materials/" + materialNames[i];
    const std::string name = src.name.empty() ? "Material " + index : src.name;
    if (auto own = createMaterial(i, materialIds[i], src, textureOf)) {
      addMaterial(materialIds[i], name, std::move(own));
      continue;
    }
    if (src.unlit) {
      auto material = part<PhUnlitMaterial3dResource>("mat:" + materialIds[i]);
      wearUnlit(*material, src);
      material->setDoubleSided(src.doubleSided);
      addMaterial(materialIds[i], name, std::move(material));
      continue;
    }
    auto material = part<PhPbrMaterial3dResource>("mat:" + materialIds[i]);
    material->setBaseColor(src.baseColor);
    material->setBaseMetalness(src.baseMetalness);
    material->setBaseDiffuseRoughness(src.baseDiffuseRoughness);
    material->setSpecularRoughness(src.specularRoughness);
    material->setSpecularWeight(src.specularWeight);
    material->setSpecularIor(src.specularIor);
    material->setSpecularColor(src.specularColor);
    material->setSpecularRoughnessAnisotropy(src.specularRoughnessAnisotropy);
    material->setGeometryTangentRotation(src.geometryTangentRotation);
    material->setCoatWeight(src.coatWeight);
    material->setCoatRoughness(src.coatRoughness);
    material->setCoatIor(src.coatIor);
    material->setCoatDarkening(src.coatDarkening);
    material->setCoatColor(src.coatColor);
    material->setCoatRoughnessAnisotropy(src.coatRoughnessAnisotropy);
    material->setGeometryCoatTangentRotation(src.geometryCoatTangentRotation);
    material->setThinFilmWeight(src.thinFilmWeight);
    material->setThinFilmThickness(src.thinFilmThickness);
    material->setThinFilmIor(src.thinFilmIor);
    material->setFuzzWeight(src.fuzzWeight);
    material->setFuzzColor(src.fuzzColor);
    material->setFuzzRoughness(src.fuzzRoughness);
    material->setTransmissionWeight(src.transmissionWeight);
    material->setTransmissionColor(src.transmissionColor);
    material->setTransmissionDepth(src.transmissionDepth);
    material->setTransmissionDispersionScale(src.transmissionDispersionScale);
    material->setTransmissionDispersionAbbeNumber(
        src.transmissionDispersionAbbeNumber);
    material->setGeometryThickness(src.geometryThickness);
    material->setGeometryThinWalled(src.geometryThinWalled);
    material->setSubsurfaceWeight(src.subsurfaceWeight);
    material->setSubsurfaceColor(src.subsurfaceColor);
    material->setSubsurfaceRadius(src.subsurfaceRadius);
    material->setSubsurfaceRadiusScale(src.subsurfaceRadiusScale);
    material->setSubsurfaceScatterAnisotropy(src.subsurfaceScatterAnisotropy);
    material->setSubsurfaceTranslucency(src.subsurfaceTranslucency);
    material->setEmissionColor(src.emissionColor);
    material->setEmissionLuminance(src.emissionLuminance);
    material->setGeometryOcclusion(src.geometryOcclusion);
    material->setDoubleSided(src.doubleSided);
    material->setTransparent(src.transparent);
    material->setAlphaCutoff(src.alphaCutoff);
    material->setBaseColorMap(mapAt(src.baseColorMap));
    material->setMetalnessRoughnessMap(mapAt(src.metalnessRoughnessMap));
    material->setNormalMap(mapAt(src.normalMap));
    material->setGeometryOcclusionMap(mapAt(src.geometryOcclusionMap));
    material->setEmissionColorMap(mapAt(src.emissionColorMap));
    material->setSpecularRoughnessAnisotropyMap(
        mapAt(src.specularRoughnessAnisotropyMap));
    material->setFuzzColorMap(mapAt(src.fuzzColorMap));
    material->setFuzzRoughnessMap(mapAt(src.fuzzRoughnessMap));
    material->setCoatWeightMap(mapAt(src.coatWeightMap));
    material->setCoatRoughnessMap(mapAt(src.coatRoughnessMap));
    material->setCoatNormalMap(mapAt(src.coatNormalMap));
    material->setUvScale(src.placement.scale);
    material->setUvOffset(src.placement.offset);
    material->setUvRotation(src.placement.rotation);
    material->setUvSet(src.placement.uvSet);
    material->setMapPlacements(src.mapPlacements);
    addMaterial(materialIds[i], name, material);
  }

  SharedShapes shapes;
  for (size_t i = 0; i < result.primitives.size(); ++i) {
    auto &primitiveData = result.primitives[i];
    const std::string index = std::to_string(i);
    const std::string meshId = "meshes/" + primitiveNames[i];
    const std::string primitiveId = "primitives/" + primitiveNames[i];

    const bool lines = primitiveData.mesh.topology == Ph3dDecodeTopology::Lines;
    static const Ph3dDecodeMaterial kNone;
    const bool hasMaterial =
        primitiveData.material >= 0 &&
        primitiveData.material < static_cast<int>(materialIds.size());
    const Ph3dDecodeMaterial &worn =
        hasMaterial ? result.materials[primitiveData.material] : kNone;
    // Lines are, whatever they wear; and a container may have made another
    // material of one that says it is (createMaterial).
    const bool unlit =
        lines ||
        (hasMaterial && std::dynamic_pointer_cast<PhUnlitMaterial3dResource>(
                            findMaterial(materialIds[primitiveData.material])));
    auto meshData = meshFromDecoded(primitiveData.mesh, worn, unlit);
    auto mesh = part<PhMesh3dResource>("mesh:" + meshId);
    shapes.give(*mesh, std::move(meshData));
    const std::string meshName = primitiveData.mesh.name.empty()
                                     ? "Mesh " + index
                                     : primitiveData.mesh.name;
    addMesh(meshId, meshName, mesh);

    // A primitive the file gave no material still has to draw. Publishing one
    // default here rather than leaving the reference empty keeps every
    // primitive answerable in the asset browser and the property panel.
    std::string materialId;
    if (lines) {
      // Lines have no normals to shade, so they get an unlit material that
      // keeps what the file said about colour; the vertex colours multiply in.
      materialId = "materials/lines/" + primitiveNames[i];
      auto material = part<PhUnlitMaterial3dResource>("mat:" + materialId);
      wearUnlit(*material, worn);
      addMaterial(materialId, "Lines " + index, std::move(material));
    } else if (hasMaterial) {
      materialId = materialIds[primitiveData.material];
    } else {
      materialId = "materials/default/" + primitiveNames[i];
      addMaterial(materialId, "Material " + index,
                  part<PhPbrMaterial3dResource>("mat:" + materialId));
    }
    addPrimitive({primitiveId, meshId, materialId});
  }

  // Without a node there is nowhere for them to be.
  if (!result.nodes.empty()) {
    const auto cameraNames = ph3dPartNames(result.cameras);
    for (size_t i = 0; i < result.cameras.size(); ++i) {
      Ph3dDecodeCamera &camera = result.cameras[i];
      addCamera("cameras/" + cameraNames[i],
                camera.name.empty() ? "Camera " + std::to_string(i)
                                    : camera.name,
                std::move(camera));
    }
    const auto lightNames = ph3dPartNames(result.lights);
    for (size_t i = 0; i < result.lights.size(); ++i) {
      Ph3dDecodeLight &light = result.lights[i];
      addLight("lights/" + lightNames[i],
               light.name.empty() ? "Light " + std::to_string(i) : light.name,
               std::move(light));
    }
  }

  Node rootNode;
  rootNode.id = "nodes/root";
  rootNode.name = "Root";
  if (result.nodes.empty()) {
    // No hierarchy: everything is already in model space.
    for (const auto &primitive : _impl->primitives)
      rootNode.primitiveIds.push_back(primitive.id);
    addNode(std::move(rootNode));
  } else {
    addHierarchy(std::move(rootNode), result);
    addPhysics(std::move(result.physics));
  }

  _impl->loaded = true;
  incrementVersion();
  prepareGpuResources();
  return true;
}

namespace {

// A key per interpolation, as the engine's channels take them.
PhKeyInterp keyInterpOf(Ph3dDecodeChannel::Interpolation interpolation) {
  switch (interpolation) {
  case Ph3dDecodeChannel::Interpolation::Step:
    return PhKeyInterp::Constant;
  case Ph3dDecodeChannel::Interpolation::CubicSpline:
    return PhKeyInterp::Bezier;
  default:
    return PhKeyInterp::Linear;
  }
}

// One decoded channel as a track: x y z for a position or a scale, w x y z
// for a rotation (which interpolates by slerp, so its tangents are not used).
PhAnimationTrack trackOf(const Ph3dDecodeChannel &channel,
                         const std::string &path) {
  using Property = Ph3dDecodeChannel::Property;
  const bool rotation = channel.property == Property::Rotation;
  const bool cubic =
      channel.interpolation == Ph3dDecodeChannel::Interpolation::CubicSpline;
  const size_t width = rotation ? 4 : 3;
  const size_t perKey = cubic ? 3 : 1;
  PhAnimationTrack track(path, rotation ? "Quaternionf" : "Vector3f");
  track.ensureChannels(width);
  const PhKeyInterp interp = rotation && cubic
                                 ? PhKeyInterp::Linear
                                 : keyInterpOf(channel.interpolation);
  // Where component c of the value lives among the decoded floats (x y z w).
  const auto component = [&](size_t c) { return rotation ? (c + 3) % 4 : c; };
  for (size_t k = 0; k < channel.times.size(); ++k) {
    const size_t base = k * perKey * width;
    const size_t value = base + (cubic ? width : 0);
    if (value + width > channel.values.size())
      break;
    for (size_t c = 0; c < width; ++c) {
      PhKeyframe key(channel.times[k], channel.values[value + component(c)],
                     interp);
      if (cubic && !rotation) {
        key.inTangent = channel.values[base + component(c)];
        key.outTangent = channel.values[base + 2 * width + component(c)];
      }
      track.channel(c).insertKey(key);
    }
  }
  return track;
}

// One target's weight from a decoded weights channel, which carries every
// target's per key; none when the channel holds fewer targets than the mesh.
std::optional<PhAnimationTrack> weightTrackOf(const Ph3dDecodeChannel &channel,
                                              size_t target, size_t targets,
                                              const std::string &path) {
  const bool cubic =
      channel.interpolation == Ph3dDecodeChannel::Interpolation::CubicSpline;
  const size_t perKey = cubic ? 3 : 1;
  if (channel.times.empty() ||
      channel.values.size() != channel.times.size() * perKey * targets)
    return std::nullopt;
  PhAnimationTrack track(path, "double");
  track.ensureChannels(1);
  for (size_t k = 0; k < channel.times.size(); ++k) {
    const size_t base = k * perKey * targets;
    PhKeyframe key(channel.times[k],
                   channel.values[base + (cubic ? targets : 0) + target],
                   keyInterpOf(channel.interpolation));
    if (cubic) {
      key.inTangent = channel.values[base + target];
      key.outTangent = channel.values[base + 2 * targets + target];
    }
    track.channel(0).insertKey(key);
  }
  return track;
}

} // namespace

std::string
PhSceneContainer3dResource::primitiveNodeName(const std::string &primitiveId) {
  std::string name = primitiveId;
  std::ranges::replace(name, '/', '_');
  return name;
}

void PhSceneContainer3dResource::addHierarchy(Node root,
                                              const Ph3dDecodeResult &result) {
  const size_t count = result.nodes.size();
  std::vector<std::vector<int>> children(count);
  std::vector<int> roots;
  for (size_t i = 0; i < count; ++i) {
    const int parent = result.nodes[i].parent;
    if (parent >= 0 && parent < static_cast<int>(count))
      children[parent].push_back(static_cast<int>(i));
    else
      roots.push_back(static_cast<int>(i));
  }

  // Names a path can find: one for every node, none shared among siblings,
  // and without the characters a path is made of.
  std::vector<std::string> names(count);
  const auto nameSiblings = [&](const std::vector<int> &siblings) {
    std::set<std::string> taken;
    for (int i : siblings) {
      std::string base = result.nodes[i].name.empty()
                             ? "Node " + std::to_string(i)
                             : result.nodes[i].name;
      std::ranges::replace(base, '/', '_');
      std::ranges::replace(base, ':', '_');
      std::ranges::replace(base, '#', '_');
      std::string name = base;
      for (int n = 1; taken.contains(name); ++n)
        name = base + " (" + std::to_string(n) + ")";
      taken.insert(name);
      names[i] = std::move(name);
    }
  };
  nameSiblings(roots);
  for (const auto &siblings : children)
    nameSiblings(siblings);
  // A parent always comes before its children, so one pass makes the paths.
  std::vector<std::string> paths(count);
  for (size_t i = 0; i < count; ++i) {
    const int parent = result.nodes[i].parent;
    paths[i] = parent >= 0 && parent < static_cast<int>(i)
                   ? paths[parent] + "/" + names[i]
                   : names[i];
  }

  const auto skinNames = ph3dPartNames(result.skins);
  const auto placesNames = ph3dPartNames(result.copies);
  for (int i : roots)
    root.childIds.push_back(nodeIdOf(i));
  addNode(std::move(root));
  for (size_t i = 0; i < count; ++i) {
    const Ph3dDecodeNode &source = result.nodes[i];
    Node node;
    node.id = nodeIdOf(static_cast<int>(i));
    node.name = names[i];
    node.transform.setPosition(source.position);
    node.transform.setRotation(source.rotation);
    node.transform.setScale(source.scale);
    for (int primitive : source.primitives)
      if (primitive >= 0 &&
          primitive < static_cast<int>(_impl->primitives.size()))
        node.primitiveIds.push_back(_impl->primitives[primitive].id);
    if (source.skin >= 0 && source.skin < static_cast<int>(result.skins.size()))
      node.skinId = "skins/" + skinNames[source.skin];
    if (source.copies >= 0 &&
        source.copies < static_cast<int>(result.copies.size()))
      node.placesId = "places/" + placesNames[source.copies];
    if (source.camera >= 0 &&
        source.camera < static_cast<int>(_impl->cameras.size()))
      node.cameraId = _impl->cameras[source.camera].id;
    if (source.light >= 0 &&
        source.light < static_cast<int>(_impl->lights.size()))
      node.lightId = _impl->lights[source.light].id;
    for (int child : children[i])
      node.childIds.push_back(nodeIdOf(child));
    node.source = source.source;
    addNode(std::move(node));
  }

  for (size_t s = 0; s < result.skins.size(); ++s) {
    const Ph3dDecodeSkin &source = result.skins[s];
    std::vector<PhSkin3dResource::Joint> joints;
    for (size_t j = 0; j < source.joints.size(); ++j) {
      const int node = source.joints[j];
      joints.push_back(
          {node >= 0 && node < static_cast<int>(count) ? paths[node] : "",
           j < source.inverseBindMatrices.size() ? source.inverseBindMatrices[j]
                                                 : PhMatrix4f::Identity()});
    }
    const std::string id = "skins/" + skinNames[s];
    auto skin = part<PhSkin3dResource>("skin:" + id);
    skin->setJoints(std::move(joints));
    const std::string index = std::to_string(s);
    addSkin(id, source.name.empty() ? "Skin " + index : source.name,
            std::move(skin));
  }

  for (size_t c = 0; c < result.copies.size(); ++c) {
    const Ph3dDecodeCopies &source = result.copies[c];
    const std::string id = "places/" + placesNames[c];
    auto places = part<PhCopyPlaces3dResource>("places:" + id);
    places->setData(
        {source.positions, source.rotations, source.scales, source.colors, {}});
    addPlaces(id,
              source.name.empty() ? "Places " + std::to_string(c) : source.name,
              std::move(places));
  }

  for (size_t a = 0; a < result.animations.size(); ++a) {
    const Ph3dDecodeAnimation &source = result.animations[a];
    PhAnimationClip clip;
    std::vector<PhAnimationTrack> tracks;
    for (const auto &channel : source.channels) {
      if (channel.node < 0 || channel.node >= static_cast<int>(count))
        continue;
      if (channel.property == Ph3dDecodeChannel::Property::Weights) {
        // A track per target of each primitive the node draws, on the
        // primitive's morph targets component, by the target's name.
        const Ph3dDecodeNode &node = result.nodes[channel.node];
        const bool onItself = drawsOnItself(node.primitives.size(),
                                            children[channel.node].size());
        for (int p : node.primitives) {
          if (p < 0 || p >= static_cast<int>(result.primitives.size()))
            continue;
          const auto &targets = result.primitives[p].mesh.morphTargets;
          const std::string owner =
              paths[channel.node] +
              (onItself ? std::string()
                        : "/" + primitiveNodeName(_impl->primitives[p].id)) +
              "#MorphTargetsComponent3d:weights[";
          if (channel.target >= 0) {
            // One target's own keys.
            if (channel.target < static_cast<int>(targets.size()))
              if (auto track =
                      weightTrackOf(channel, 0, 1,
                                    owner + targets[channel.target].name + "]"))
                tracks.push_back(std::move(*track));
            continue;
          }
          for (size_t t = 0; t < targets.size(); ++t)
            if (auto track = weightTrackOf(channel, t, targets.size(),
                                           owner + targets[t].name + "]"))
              tracks.push_back(std::move(*track));
        }
        continue;
      }
      static constexpr const char *kProperty[] = {"position", "rotation",
                                                  "scale"};
      tracks.push_back(
          trackOf(channel, paths[channel.node] + ":" +
                               kProperty[static_cast<int>(channel.property)]));
    }
    clip.setTracks(std::move(tracks));
    // A take from a file is a cycle more often than not: shown looping, it
    // can be seen whole.
    clip.setLoop(true);
    const std::string index = std::to_string(a);
    auto resource = part<PhAnimationClipResource>("anim:animations/" + index);
    resource->setClip(std::move(clip));
    addAnimation("animations/" + index,
                 source.name.empty() ? "Animation " + index : source.name,
                 std::move(resource));
  }
}

std::string PhSceneContainer3dResource::nodeIdOf(int index) {
  return "nodes/" + std::to_string(index);
}

const Ph3dDecodePhysics &PhSceneContainer3dResource::physics() const {
  return _impl->physics;
}

std::shared_ptr<PhCollisionShapeResource>
PhSceneContainer3dResource::collisionShape(int index) const {
  return index >= 0 && index < static_cast<int>(_impl->shapes.size())
             ? _impl->shapes[index]
             : nullptr;
}

std::shared_ptr<PhPhysicsMaterialResource>
PhSceneContainer3dResource::collisionSurface(int index) const {
  return index >= 0 && index < static_cast<int>(_impl->surfaces.size())
             ? _impl->surfaces[index]
             : nullptr;
}

void PhSceneContainer3dResource::addPhysics(Ph3dDecodePhysics &&physics) {
  const auto shapeNames = ph3dPartNames(physics.shapes);
  for (size_t i = 0; i < physics.shapes.size(); ++i) {
    const Ph3dDecodePhysics::Shape &source = physics.shapes[i];
    const std::string id = "shape:shapes/" + shapeNames[i];
    auto shape = part<PhCollisionShapeResource>(id);
    shape->setShapeType(source.type);
    shape->setHalfExtents(source.halfExtents);
    shape->setRadius(source.radius);
    shape->setHeight(source.height);
    if (source.primitive >= 0 &&
        source.primitive < static_cast<int>(_impl->primitives.size()))
      shape->setMesh(PhRef<PhMesh3dResource>(
          findMesh(_impl->primitives[source.primitive].meshId)));
    addResource(
        id, source.name.empty() ? "Shape " + std::to_string(i) : source.name,
        "CollisionShapeResource", shape);
    _impl->shapes.push_back(std::move(shape));
  }
  const auto surfaceNames = ph3dPartNames(physics.surfaces);
  for (size_t i = 0; i < physics.surfaces.size(); ++i) {
    const Ph3dDecodePhysics::Surface &source = physics.surfaces[i];
    const std::string id = "surface:surfaces/" + surfaceNames[i];
    auto surface = part<PhPhysicsMaterialResource>(id);
    surface->setFriction(source.friction);
    surface->setRestitution(source.restitution);
    surface->setDensity(source.density);
    addResource(
        id, source.name.empty() ? "Surface " + std::to_string(i) : source.name,
        "PhysicsMaterialResource", surface);
    _impl->surfaces.push_back(std::move(surface));
  }
  _impl->physics = std::move(physics);
}

bool PhSceneContainer3dResource::loadSource(const std::string &path) {
  return loadFromFile(path);
}

void PhSceneContainer3dResource::markSceneContentsLoaded() {
  _impl->loaded = true;
  incrementVersion();
  ++_impl->contentsVersion;
}

namespace {

// A choice for each set, as PhMeta::Widget "parameters" lists them.
PhVariant variantChoices(const PhSceneContainer3dResource &container) {
  using Members = std::map<std::string, PhVariant>;
  const auto &sets = container.variantSets();
  auto choices = std::make_shared<std::vector<PhVariant>>();
  for (const auto &set : sets) {
    const bool shared =
        std::ranges::count(sets, set.name, &Ph3dDecodeVariantSet::name) > 1;
    // What a set without a pick is, first.
    std::string options =
        "\tAs in the file (" +
        (set.authored.empty() ? std::string("none") : set.authored) + ")";
    for (const auto &option : set.options)
      options += "\n" + option;
    choices->emplace_back(std::make_shared<Members>(Members{
        {"name", PhVariant(set.key)},
        {"label",
         PhVariant(shared ? set.name + " (" + set.owner + ")" : set.name)},
        {"type", PhVariant(std::string("choice"))},
        {"options", PhVariant(options)},
        {"description",
         PhVariant("Which version of " + set.owner + " is taken.")},
    }));
  }
  return PhVariant(std::move(choices));
}

} // namespace

PH_REGISTRATION {
  PhType<PhSceneContainer3dResource>("SceneContainer3dResource")
      .module("Resource")
      .constructor<>()
      .base<PhResourceContainer>()
      .typeMeta(PhMeta::CodecExtensions, "Ph3dCodecInterface")
      .typeMeta(PhMeta::Preload, false)
      .typeMeta(PhMeta::AssetKind, "scene3d")
      .typeMeta(PhMeta::AssetPreview, "scene3d")
      .typeMeta(PhMeta::AssetIcon, "package")
      .typeMeta(PhMeta::AssetColor, "#4ec9b0")
      .method("loadFromFile", &PhSceneContainer3dResource::loadFromFile)
      .method("prepareGpuResources",
              &PhSceneContainer3dResource::prepareGpuResources)
      .method("meshCount", &PhSceneContainer3dResource::meshCount)
      .method("materialCount", &PhSceneContainer3dResource::materialCount)
      .method("textureCount", &PhSceneContainer3dResource::textureCount)
      .method("cameraCount", &PhSceneContainer3dResource::cameraCount)
      .method("lightCount", &PhSceneContainer3dResource::lightCount)
      .method("primitiveCount", &PhSceneContainer3dResource::primitiveCount)
      .method("nodeCount", &PhSceneContainer3dResource::nodeCount)
      .property(
          "variants",
          [](const PhSceneContainer3dResource &container) {
            return PhVariant(std::make_shared<std::map<std::string, PhVariant>>(
                container.variants()));
          },
          [](PhSceneContainer3dResource &container, const PhVariant &value) {
            const auto picks = value.getAs<std::map<std::string, PhVariant>>();
            container.setVariants(picks ? *picks
                                        : std::map<std::string, PhVariant>());
          })
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "variantSets")
      .meta(PhMeta::Description,
            "Which versions of its parts are taken, where the file offers "
            "several and not the ones it says.")
      .property("scale", &PhSceneContainer3dResource::scale,
                &PhSceneContainer3dResource::setScale)
      .meta(PhMeta::Min, 0.000001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Decimals, 6)
      .meta(PhMeta::EditorVisibleWhen, "isScalable")
      .meta(PhMeta::Description,
            "How large the model stands, by what the file says: for a file "
            "whose units are not metres. Every use of the model in a scene "
            "follows, but for those that were unpacked.")
      .readOnlyProperty("isScalable", &PhSceneContainer3dResource::isScalable)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("foldEmptyNodes", &PhSceneContainer3dResource::foldEmptyNodes,
                &PhSceneContainer3dResource::setFoldEmptyNodes)
      .meta(PhMeta::EditorVisibleWhen, "isFoldable")
      .meta(PhMeta::Description,
            "Leaves out the nodes that hold nothing but one other node, which "
            "tools wrap a model in. Those its bones, animations and physics "
            "are on stay.")
      .readOnlyProperty("isFoldable", &PhSceneContainer3dResource::isFoldable)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("variantSets", &variantChoices)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("isLoaded", &PhSceneContainer3dResource::isLoaded)
      .readOnlyProperty("isGpuReady", &PhSceneContainer3dResource::isGpuReady);
}
