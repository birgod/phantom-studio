#include "PhUrdfImporter.hpp"

#include <asset/PhAssetMeta.hpp>
#include <asset/PhAssetServer.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <core/PhLog.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhMeshSimplify.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <math/PhQuaternion.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/PhDropServer.hpp>
#include "PhRosAxes.hpp"
#include "PhUrdfModel.hpp"
#include "PhUrdfPaths.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

void setUrdfPose(PhNode3d &node, const PhUrdfPose &pose) {
  node.transform().setPosition(PhRosAxes::point(pose.xyz));
  node.transform().setRotation(PhRosAxes::rotation(
      PhQuaternionf::fromEuler(pose.rpy.x(), pose.rpy.y(), pose.rpy.z())));
}

namespace {

// A codec hands back a Z-up file turned into the engine's frame: ROS's
// (x, y, z) as (x, z, y), whatever the format (see Ph3dCodec.hpp). This is
// that turned back, in the link's frame again.
PhVector3f rosFromCodec(const PhVector3f &v) { return {v.x(), v.z(), v.y()}; }

// What a codec made of a mesh file: one mesh with a sub-mesh per material, in
// the scene's frame, and for each sub-mesh slot the file's material (null for
// a primitive the file gave none, which the URDF's material then paints).
struct DecodedMesh {
  std::shared_ptr<PhMesh3dResource> mesh;
  std::vector<std::shared_ptr<PhMaterial3dResource>> slotMaterials;
};

std::shared_ptr<PhImage> toImage(const Ph3dDecodeTexture &texture) {
  PhImage::Format format = PhImage::Format::Unknown;
  switch (texture.channels) {
  case 1:
    format = PhImage::Format::R8;
    break;
  case 3:
    format = PhImage::Format::RGB8;
    break;
  case 4:
    format = PhImage::Format::RGBA8;
    break;
  default:
    return nullptr;
  }
  auto image = std::make_shared<PhImage>(texture.width, texture.height, format);
  if (texture.data.size() < image->totalBytes())
    return nullptr;
  std::memcpy(image->data(), texture.data.data(), image->totalBytes());
  return image;
}

std::shared_ptr<PhPbrMaterial3dResource>
toMaterial(const Ph3dDecodeMaterial &src,
           const std::vector<std::shared_ptr<PhTextureResource>> &textures) {
  auto mapAt = [&textures](int index) -> PhRef<PhTextureResource> {
    if (index < 0 || index >= static_cast<int>(textures.size()))
      return {};
    return PhRef<PhTextureResource>(textures[index]);
  };
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setName(src.name);
  material->setBaseColor(src.baseColor);
  material->setBaseMetalness(src.baseMetalness);
  material->setBaseDiffuseRoughness(src.baseDiffuseRoughness);
  material->setSpecularRoughness(src.specularRoughness);
  material->setSpecularWeight(src.specularWeight);
  material->setSpecularIor(src.specularIor);
  material->setSpecularColor(src.specularColor);
  material->setCoatWeight(src.coatWeight);
  material->setCoatRoughness(src.coatRoughness);
  material->setCoatIor(src.coatIor);
  material->setCoatDarkening(src.coatDarkening);
  material->setCoatRoughnessAnisotropy(src.coatRoughnessAnisotropy);
  material->setGeometryCoatTangentRotation(src.geometryCoatTangentRotation);
  material->setEmissionColor(src.emissionColor);
  material->setEmissionLuminance(src.emissionLuminance);
  material->setGeometryOcclusion(src.geometryOcclusion);
  material->setDoubleSided(src.doubleSided);
  material->setTransparent(src.transparent);
  material->setBaseColorMap(mapAt(src.baseColorMap));
  material->setMetalnessRoughnessMap(mapAt(src.metalnessRoughnessMap));
  material->setNormalMap(mapAt(src.normalMap));
  material->setGeometryOcclusionMap(mapAt(src.geometryOcclusionMap));
  material->setEmissionColorMap(mapAt(src.emissionColorMap));
  material->setUvScale(src.placement.scale);
  material->setUvOffset(src.placement.offset);
  material->setUvRotation(src.placement.rotation);
  material->setUvSet(src.placement.uvSet);
  material->setMapPlacements(src.mapPlacements);
  return material;
}

// Reads a mesh file into the link's frame, scaled as the URDF says. A URDF's
// meshes are in metres with z up, so that is what is asked of a codec for a
// format that does not say (STL, OBJ); one that does (Collada) is believed.
// `onTexture` publishes each of the file's textures as it is made. Simplified
// within `simplifyError` (metres) to draw; 0 keeps every triangle.
bool decodeMeshFile(
    const std::string &file, const PhVector3f &scale, float simplifyError,
    DecodedMesh &out,
    const std::function<void(int, const std::shared_ptr<PhTextureResource> &)>
        &onTexture) {
  const std::string extension =
      PhFilePath::toUtf8(PhFilePath::fromUtf8(file).extension());
  Ph3dCodecInterface *codec = Ph3dCodecForExtension(extension);
  if (!codec) {
    PH_LOG_WARN("URDF: no 3D codec reads '{}' -- the plugin that reads {} "
                "files may be turned off",
                file, extension);
    return false;
  }
  Ph3dDecodeResult result;
  const Ph3dDecodeParams params{{"upAxis", PhVariant("z")},
                                {"unitScale", PhVariant(1.0)}};
  if (!codec->decode(file, result, params))
    return false;
  // A link's mesh is geometry, not a model to animate.
  ph3dFlatten(result);

  std::vector<std::shared_ptr<PhTextureResource>> textures(
      result.textures.size());
  for (size_t i = 0; i < result.textures.size(); ++i) {
    auto image = toImage(result.textures[i]);
    if (!image)
      continue;
    const auto &source = result.textures[i];
    auto texture = std::make_shared<PhImageTextureResource>(source.wrapU);
    texture->setWrapV(source.wrapV);
    texture->setMinFilter(source.minFilter);
    texture->setMagFilter(source.magFilter);
    texture->setImage(std::move(image));
    onTexture(static_cast<int>(i), texture);
    textures[i] = std::move(texture);
  }
  std::vector<std::shared_ptr<PhMaterial3dResource>> fileMaterials;
  for (const auto &material : result.materials)
    fileMaterials.push_back(toMaterial(material, textures));

  // Negative scale mirrors the mesh; the two changes of axes are a rotation
  // together, so only the scale can turn the triangles over.
  const bool mirrored = scale.x() * scale.y() * scale.z() < 0.0f;
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> indices;
  auto meshData = std::make_shared<PhMesh3d>();
  std::unordered_map<int, uint32_t> slotByMaterial;
  for (const auto &primitive : result.primitives) {
    // Lines have no surface to show a robot's body with.
    if (primitive.mesh.topology != Ph3dDecodeTopology::Triangles ||
        primitive.mesh.vertices.empty())
      continue;
    const auto base = static_cast<uint32_t>(vertices.size());
    for (const auto &src : primitive.mesh.vertices) {
      const PhVector3f position =
          rosFromCodec(src.position).cwiseProduct(scale);
      PhVector3f normal = rosFromCodec(src.normal).cwiseQuotient(scale);
      if (normal.lengthSquared() > 0.0f)
        normal = normal.normalized();
      vertices.push_back({PhRosAxes::point(position), PhRosAxes::point(normal),
                          src.color, src.texCoord});
    }
    const auto firstIndex = static_cast<uint32_t>(indices.size());
    if (primitive.mesh.indices.empty())
      for (uint32_t i = 0; i < primitive.mesh.vertices.size(); ++i)
        indices.push_back(base + i);
    else
      for (const uint32_t index : primitive.mesh.indices)
        indices.push_back(base + index);
    if (mirrored)
      for (size_t i = firstIndex; i + 2 < indices.size(); i += 3)
        std::swap(indices[i + 1], indices[i + 2]);

    const int material =
        primitive.material >= 0 &&
                primitive.material < static_cast<int>(fileMaterials.size())
            ? primitive.material
            : -1;
    auto [slot, added] = slotByMaterial.try_emplace(
        material, static_cast<uint32_t>(out.slotMaterials.size()));
    if (added)
      out.slotMaterials.push_back(material >= 0 ? fileMaterials[material]
                                                : nullptr);
    meshData->addSubMesh({firstIndex,
                          static_cast<uint32_t>(indices.size()) - firstIndex, 0,
                          slot->second});
  }
  if (vertices.empty()) {
    PH_LOG_WARN("URDF: '{}' has no triangles", file);
    return false;
  }
  const auto vertexCount = static_cast<uint32_t>(vertices.size());
  meshData->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertexCount * sizeof(PhMesh3d::Vertex)),
      vertexCount);
  const auto indexCount = static_cast<uint32_t>(indices.size());
  meshData->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indexCount * sizeof(uint32_t)),
      indexCount);
  const uint32_t before = meshData->indexCount() / 3;
  auto drawn = phSimplifyRenderMesh(meshData, simplifyError);
  if (drawn != meshData)
    PH_LOG_INFO("URDF: '{}' draws with {} of its {} triangles (within {} mm)",
                PhFilePath::toUtf8(PhFilePath::fromUtf8(file).filename()),
                drawn->indexCount() / 3, before, simplifyError * 1000.0f);
  out.mesh = std::make_shared<PhMesh3dResource>(std::move(drawn));
  return true;
}

// A box, cylinder or sphere, made in the scene's frame. A URDF cylinder runs
// along the link's z, which is the scene's y -- the engine's cylinder axis.
std::shared_ptr<PhMesh3dResource> makePrimitiveMesh(const PhUrdfGeometry &g) {
  switch (g.type) {
  case PhUrdfGeometry::Type::Box: {
    const PhVector3f size = PhRosAxes::extents(g.size);
    return std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(size.x(), size.y(), size.z()));
  }
  case PhUrdfGeometry::Type::Cylinder:
    return std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeCylinderGeometry(g.radius, g.length));
  case PhUrdfGeometry::Type::Sphere:
    return std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeSphereGeometry(g.radius));
  default:
    return nullptr;
  }
}

// What tells two visuals they can share one mesh.
std::string meshKey(const PhUrdfGeometry &g, const std::string &file) {
  switch (g.type) {
  case PhUrdfGeometry::Type::Box:
    return std::format("box {} {} {}", g.size.x(), g.size.y(), g.size.z());
  case PhUrdfGeometry::Type::Cylinder:
    return std::format("cylinder {} {}", g.radius, g.length);
  case PhUrdfGeometry::Type::Sphere:
    return std::format("sphere {}", g.radius);
  case PhUrdfGeometry::Type::Mesh:
    return std::format("mesh {} {} {} {}", file, g.scale.x(), g.scale.y(),
                       g.scale.z());
  default:
    return {};
  }
}

uint32_t slotCount(const PhMesh3dResource &mesh) {
  uint32_t count = 1;
  for (const auto &subMesh : mesh.subMeshes())
    count = std::max(count, subMesh.materialSlotIndex + 1);
  return count;
}

} // namespace

std::string PhUrdfContainer3dResource::visualMeshId(const std::string &link,
                                                    int index) {
  return "visual/" + link + "/" + std::to_string(index);
}

std::string PhUrdfContainer3dResource::visualMaterialId(const std::string &link,
                                                        int index, int slot) {
  return "visual/" + link + "/" + std::to_string(index) + "/material/" +
         std::to_string(slot);
}

std::string PhUrdfContainer3dResource::collisionMeshId(const std::string &link,
                                                       int index) {
  return "collision/" + link + "/" + std::to_string(index);
}

void PhUrdfContainer3dResource::setVisualSimplifyError(float metres) {
  metres = std::max(0.0f, metres);
  if (_visualSimplifyError == metres)
    return;
  _visualSimplifyError = metres;
  notifyPropertyChanged("visualSimplifyError");
}

bool PhUrdfContainer3dResource::loadSource(const std::string &path) {
  setOwnSource(path);
  if (!looksLikeUrdf(path))
    return false;
  PhUrdfRobot robot;
  std::string error;
  if (!loadUrdfFile(path, robot, &error)) {
    PH_LOG_ERROR("URDF: cannot read '{}': {}", path, error);
    return false;
  }

  clearSceneContents();
  const PhUrdfPaths paths(path);

  // The URDF's own materials, published once each and only when used.
  std::unordered_map<std::string, std::string> materialIdByName;
  std::string defaultMaterialId;
  const auto urdfMaterial = [&](const std::string &name) -> std::string {
    const auto it = robot.materials.find(name);
    if (it == robot.materials.end()) {
      if (defaultMaterialId.empty()) {
        defaultMaterialId = "material/default";
        addMaterial(defaultMaterialId, "Default",
                    std::make_shared<PhPbrMaterial3dResource>());
      }
      return defaultMaterialId;
    }
    if (const auto known = materialIdByName.find(name);
        known != materialIdByName.end())
      return known->second;
    const PhUrdfMaterial &source = it->second;
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    if (source.color) {
      material->setBaseColor(*source.color);
      material->setTransparent(source.color->a < 1.0f);
    }
    if (!source.texture.empty()) {
      const std::string file = paths.resolve(source.texture);
      auto image = std::make_shared<PhImage>();
      if (!file.empty() && PhReadImage(file, *image)) {
        auto texture = std::make_shared<PhImageTextureResource>();
        texture->setImage(std::move(image));
        addTexture("material/" + name + "/texture", name, texture);
        material->setBaseColorMap(PhRef<PhTextureResource>(texture));
      } else {
        PH_LOG_WARN("URDF: material '{}' names texture '{}', which is not on "
                    "this machine",
                    name, source.texture);
      }
    }
    const std::string id = "material/" + name;
    addMaterial(id, name, std::move(material));
    materialIdByName.emplace(name, id);
    return id;
  };

  struct SharedMesh {
    std::string id;
    // The file's material for each slot, by id; empty for a slot the URDF's
    // material paints.
    std::vector<std::string> slotMaterialIds;
  };
  std::unordered_map<std::string, SharedMesh> meshByKey;
  // The mesh for `geometry` under `meshId`, published the first time its
  // file and scale come up and aliased after. Null when there is none to
  // show: a file not on this machine, one no codec reads.
  const auto publishMesh =
      [&](const std::string &link, const PhUrdfGeometry &geometry,
          const std::string &meshId) -> const SharedMesh * {
    std::string file;
    if (geometry.type == PhUrdfGeometry::Type::Mesh) {
      file = paths.resolve(geometry.filename);
      if (file.empty()) {
        PH_LOG_WARN("URDF: link '{}' uses '{}', which is not on this "
                    "machine -- add the folder holding its package to the "
                    "ROS settings' package paths",
                    link, geometry.filename);
        return nullptr;
      }
      if (geometry.scale.x() == 0.0f || geometry.scale.y() == 0.0f ||
          geometry.scale.z() == 0.0f) {
        PH_LOG_WARN("URDF: link '{}' scales '{}' to nothing", link,
                    geometry.filename);
        return nullptr;
      }
    }
    const std::string key = meshKey(geometry, file);
    if (key.empty())
      return nullptr;
    if (const auto shared = meshByKey.find(key); shared != meshByKey.end()) {
      addMeshAlias(meshId, shared->second.id);
      return &shared->second;
    }

    SharedMesh entry{meshId, {}};
    std::shared_ptr<PhMesh3dResource> mesh;
    if (geometry.type == PhUrdfGeometry::Type::Mesh) {
      DecodedMesh decoded;
      const std::string prefix = meshId + "/";
      const std::string fileName =
          PhFilePath::toUtf8(PhFilePath::fromUtf8(file).filename());
      const auto publishTexture =
          [&](int index, const std::shared_ptr<PhTextureResource> &t) {
            addTexture(prefix + "texture/" + std::to_string(index), fileName,
                       t);
          };
      if (!decodeMeshFile(file, geometry.scale, _visualSimplifyError, decoded,
                          publishTexture))
        return nullptr;
      mesh = std::move(decoded.mesh);
      for (size_t s = 0; s < decoded.slotMaterials.size(); ++s) {
        std::string id;
        if (const auto &material = decoded.slotMaterials[s]) {
          id = prefix + "file_material/" + std::to_string(s);
          addMaterial(id,
                      material->name().empty() ? fileName : material->name(),
                      material);
        }
        entry.slotMaterialIds.push_back(std::move(id));
      }
    } else {
      mesh = makePrimitiveMesh(geometry);
    }
    if (!mesh)
      return nullptr;
    addMesh(meshId, link, mesh);
    return &meshByKey.emplace(key, std::move(entry)).first->second;
  };

  for (const PhUrdfLink &link : robot.links) {
    for (int v = 0; v < static_cast<int>(link.visuals.size()); ++v) {
      const PhUrdfVisual &visual = link.visuals[static_cast<size_t>(v)];
      const std::string meshId = visualMeshId(link.name, v);
      const SharedMesh *shared =
          publishMesh(link.name, visual.geometry, meshId);
      if (!shared)
        continue;

      // Like rviz: a sub-mesh keeps the material its file gave it, and the
      // URDF's material paints what the file left bare.
      const uint32_t slots = slotCount(*findMesh(meshId));
      for (uint32_t s = 0; s < slots; ++s) {
        const auto &fromFile = shared->slotMaterialIds;
        const std::string sharedId = s < fromFile.size() && !fromFile[s].empty()
                                         ? fromFile[s]
                                         : urdfMaterial(visual.material);
        addMaterialAlias(visualMaterialId(link.name, v, static_cast<int>(s)),
                         sharedId);
      }
    }
    // Primitive colliders need no mesh; a mesh one is often the visual's own
    // file, which it then shares.
    for (int c = 0; c < static_cast<int>(link.collisions.size()); ++c) {
      const PhUrdfGeometry &geometry =
          link.collisions[static_cast<size_t>(c)].geometry;
      if (geometry.type == PhUrdfGeometry::Type::Mesh)
        publishMesh(link.name, geometry, collisionMeshId(link.name, c));
    }
  }

  markSceneContentsLoaded();
  prepareGpuResources();
  return true;
}

PH_REGISTRATION {
  PhType<PhUrdfContainer3dResource>("UrdfContainer3dResource")
      .module("ROS")
      .constructor<>()
      .base<PhSceneContainer3dResource>()
      .typeMeta(PhMeta::Extensions, "urdf")
      .typeMeta(PhMeta::Preload, false)
      .property("visualSimplifyError",
                &PhUrdfContainer3dResource::visualSimplifyError,
                &PhUrdfContainer3dResource::setVisualSimplifyError)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.0001)
      .meta(PhMeta::Decimals, 4)
      .meta(PhMeta::Description,
            "How far a visual mesh may stray from its file, in metres, to draw "
            "with fewer triangles. 0 keeps every one. Applies when the URDF "
            "is next loaded.");
}

std::unique_ptr<PhNode3d> importUrdfScene(const std::string &path,
                                          PhUrdfContainer3dResource *resources,
                                          const PhUrdfPhysicsOptions &physics) {
  if (!looksLikeUrdf(path))
    return nullptr;

  // Plain file imports have no asset to resolve: build the same resources
  // privately, so the subtree looks the same either way.
  std::shared_ptr<PhUrdfContainer3dResource> inlineResources;
  if (!resources) {
    inlineResources = std::make_shared<PhUrdfContainer3dResource>();
    if (!inlineResources->loadSource(path))
      return nullptr;
    resources = inlineResources.get();
  }

  PhUrdfRobot robot;
  std::string error;
  if (!loadUrdfFile(path, robot, &error)) {
    PH_LOG_ERROR("URDF: cannot read '{}': {}", path, error);
    return nullptr;
  }

  std::unordered_map<std::string, std::vector<const PhUrdfJoint *>> jointsFrom;
  for (const PhUrdfJoint &joint : robot.joints)
    jointsFrom[joint.parent].push_back(&joint);

  auto root = std::make_unique<PhNode3d>(robot.name);
  std::unordered_map<std::string, PhNode3d *> linkNodes;
  const auto buildLink = [&](auto &self, const PhUrdfLink &link,
                             PhNode3d &node) -> void {
    linkNodes[link.name] = &node;
    for (int v = 0; v < static_cast<int>(link.visuals.size()); ++v) {
      auto mesh = resources->findMesh(
          PhUrdfContainer3dResource::visualMeshId(link.name, v));
      if (!mesh)
        continue;
      const PhUrdfVisual &visual = link.visuals[static_cast<size_t>(v)];
      auto *visualNode = node.createChild(
          visual.name.empty() ? "visual_" + std::to_string(v) : visual.name);
      setUrdfPose(*visualNode, visual.origin);

      std::vector<std::shared_ptr<PhMaterial3dResource>> materials;
      const uint32_t slots = slotCount(*mesh);
      for (uint32_t s = 0; s < slots; ++s)
        materials.push_back(
            resources->findMaterial(PhUrdfContainer3dResource::visualMaterialId(
                link.name, v, static_cast<int>(s))));
      auto meshComponent = std::make_shared<PhMeshComponent3d>();
      meshComponent->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
      visualNode->addComponent(std::move(meshComponent));
      auto renderer = std::make_shared<PhMeshRendererComponent3d>();
      renderer->setMaterials(std::move(materials));
      visualNode->addComponent(std::move(renderer));
    }

    if (const auto it = jointsFrom.find(link.name); it != jointsFrom.end())
      for (const PhUrdfJoint *joint : it->second) {
        const PhUrdfLink *child = robot.findLink(joint->child);
        auto *childNode = node.createChild(child->name);
        setUrdfPose(*childNode, joint->origin);
        self(self, *child, *childNode);
      }
  };

  const auto roots = robot.rootLinks();
  if (roots.size() > 1)
    PH_LOG_WARN("URDF: '{}' has {} root links; a robot has one", path,
                roots.size());
  for (const PhUrdfLink *link : roots)
    buildLink(buildLink, *link, *root->createChild(link->name));
  addUrdfPhysics(robot, *root, linkNodes, *resources, physics);
  return root;
}

std::unique_ptr<PhNode3d> importUrdf(const std::string &path,
                                     PhDropServer &drops,
                                     const PhUrdfPhysicsOptions &physics) {
  // Resolve the asset first: opening it publishes the resources under stable
  // ids, which the subtree then references so a saved scene can find them
  // again. The asset's path names it; the URDF is its source.
  std::shared_ptr<PhUrdfContainer3dResource> resources;
  std::string file = path;
  if (auto *rs = drops.resourceServer())
    if (auto *as = drops.assetServer())
      if (const PhAsset *asset = as->findByPath(path)) {
        as->openAsset(path);
        resources = std::dynamic_pointer_cast<PhUrdfContainer3dResource>(
            rs->findById(asset->id));
        file = PhAssetServer::resolveSource(*asset);
      }
  return importUrdfScene(file, resources.get(), physics);
}

std::unique_ptr<PhNode3d> importUrdfDrop(const PhDropPayload &payload,
                                         PhDropServer &instancer) {
  return importUrdf(payload.path, instancer);
}
