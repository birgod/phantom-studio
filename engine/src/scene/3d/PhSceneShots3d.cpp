#include "scene/3d/PhSceneShots3d.hpp"

#include "PhEngine.hpp"
#include "core/PhMeshRebuild.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhHalf.hpp"
#include "render/PhCopyPoses.hpp"
#include "render/PhDistanceField.hpp"
#include "render/PhMeshPlacements.hpp"
#include "render/PhPostEffects.hpp"
#include "resource/3d/PhHoldoutMaterial3dResource.hpp"
#include "resource/3d/PhLitMaterial3dResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhShadowCatcherMaterial3dResource.hpp"
#include "resource/3d/PhUnlitMaterial3dResource.hpp"
#include "scene/3d/PhLightSource3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhSceneWalks3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhDecalComponent3d.hpp"
#include "scene/3d/components/PhEnvironmentComponent3d.hpp"
#include "scene/3d/components/PhFogComponent3d.hpp"
#include "scene/3d/components/PhFurComponent3d.hpp"
#include "scene/3d/components/PhGridRendererComponent3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshCopiesComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhParticleComponent3d.hpp"
#include "scene/3d/components/PhSolidComponent3d.hpp"
#include "scene/3d/components/PhVisibleRangeComponent3d.hpp"
#include "scene/3d/components/PhVolumeFieldComponent3d.hpp"
#include "scene/3d/components/PhWaterSurfaceComponent3d.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <numeric>
#include <span>
#include <unordered_map>
#include <utility>

namespace {
using Shot = PhSceneShot;
using Surface = PhSceneShot::Surface;

constexpr float kPi = std::numbers::pi_v<float>;
// The most vertices of copies bent each by itself.
constexpr size_t kMostBent = 20'000'000;

float lightOf(float seen) { return std::pow(std::max(seen, 0.0f), 2.2f); }
// A colour for a display as light.
PhColor lightOf(const PhColor &seen) {
  return {lightOf(seen.r), lightOf(seen.g), lightOf(seen.b), seen.a};
}
PhColor times(const PhColor &color, float by) {
  return {color.r * by, color.g * by, color.b * by, color.a};
}
PhVector3f column(const PhMatrix4f &matrix, int at) {
  return {matrix(0, at), matrix(1, at), matrix(2, at)};
}

PhMatrix4f matrixOf(const PhMeshCopy &copy) {
  PhMatrix4f matrix = PhMatrix4f::Identity();
  for (int row = 0; row < 3; ++row)
    for (int i = 0; i < 4; ++i)
      matrix(row, i) = copy.rows[row * 4 + i];
  return matrix;
}

// Where they are that stand in `placements`, those not shown left out;
// `numbers` gets which of the copies each is.
std::vector<Shot::Place> placesIn(const PhMeshPlacements &placements,
                                  std::vector<uint32_t> *numbers = nullptr) {
  static_assert(sizeof(PhMeshCopy) == PhMeshPlacements::Stride);
  std::vector<Shot::Place> places;
  std::vector<uint8_t> bytes;
  if (!placements || !placements.buffer->read(bytes))
    return places;
  const size_t count =
      std::min<size_t>(placements.count, bytes.size() / sizeof(PhMeshCopy));
  places.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    PhMeshCopy copy;
    std::memcpy(&copy, bytes.data() + i * sizeof(copy), sizeof(copy));
    Shot::Place place{
        matrixOf(copy),
        {copy.color[0], copy.color[1], copy.color[2], copy.color[3]}};
    if (place.toWorld.toEigen().topLeftCorner<3, 3>().isZero(0.0f))
      continue;
    places.push_back(place);
    if (numbers)
      numbers->push_back(static_cast<uint32_t>(i));
  }
  return places;
}

std::shared_ptr<const PhMesh3d> meshOf(std::vector<PhMesh3d::Vertex> vertices,
                                       const std::vector<uint32_t> &indices) {
  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  return mesh;
}

// Where in the picture of a layout that is not equirectangular `way` is seen:
// environment.hlsli's.
PhVector2f placeIn(PhEnvironmentLayout layout, const PhVector3f &way) {
  if (layout == PhEnvironmentLayout::Domemaster) {
    const float r =
        std::min(std::acos(std::clamp(way.y(), -1.0f, 1.0f)) / (0.5f * kPi),
                 1.0f) *
        0.5f;
    const float phi = std::atan2(way.z(), way.x());
    return {0.5f + r * std::cos(phi), 0.5f + r * std::sin(phi)};
  }
  const float x = std::abs(way.x()), y = std::abs(way.y()),
              z = std::abs(way.z());
  float column = 1.0f, row = 1.0f, u = 0.0f, v = 0.0f, most = z;
  if (x >= y && x >= z) {
    most = x;
    column = way.x() > 0.0f ? 2.0f : 0.0f;
    u = way.x() > 0.0f ? -way.z() : way.z();
    v = -way.y();
  } else if (y >= z) {
    most = y;
    row = way.y() > 0.0f ? 0.0f : 2.0f;
    u = way.x();
    v = way.y() > 0.0f ? way.z() : -way.z();
  } else {
    column = way.z() > 0.0f ? 1.0f : 3.0f;
    u = way.z() > 0.0f ? way.x() : -way.x();
    v = -way.y();
  }
  // Not past the face, where the next is not beside it.
  const auto within = [&](float at) {
    return std::clamp(at / std::max(most, 1e-9f), -0.998f, 0.998f) * 0.5f +
           0.5f;
  };
  return {(column + within(u)) / 4.0f, (row + within(v)) / 3.0f};
}

// Any other layout as an equirectangular one.
std::shared_ptr<const Shot::Picture> unrolled(const Shot::Picture &from,
                                              PhEnvironmentLayout layout) {
  auto to = std::make_shared<Shot::Picture>();
  to->height = std::clamp(from.height, 16, 4096);
  to->width = to->height * 2;
  to->isLight = from.isLight;
  const size_t bytes = from.isLight ? 8 : 4;
  to->pixels.resize(size_t(to->width) * size_t(to->height) * bytes);
  for (int y = 0; y < to->height; ++y)
    for (int x = 0; x < to->width; ++x) {
      PhVector3f way;
      phEnvUvToDirection({(float(x) + 0.5f) / float(to->width),
                          (float(y) + 0.5f) / float(to->height)},
                         PhEnvironmentLayout::Equirectangular, way);
      const PhVector2f at = placeIn(layout, way);
      const int column =
          std::clamp(int(at.x() * float(from.width)), 0, from.width - 1);
      const int row =
          std::clamp(int(at.y() * float(from.height)), 0, from.height - 1);
      std::memcpy(to->pixels.data() +
                      (size_t(y) * size_t(to->width) + size_t(x)) * bytes,
                  from.pixels.data() +
                      (size_t(row) * size_t(from.width) + size_t(column)) *
                          bytes,
                  bytes);
    }
  return to;
}

PhGpuDevice *gpu() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  return server ? server->device() : nullptr;
}
} // namespace

struct PhSceneShots3d::Impl {
  // ── Kept from shot to shot ─────────────────────────────────────────────────
  struct Kept {
    std::weak_ptr<PhTextureResource> of;
    uint64_t version = 0;
    PhGpuTexture *texture = nullptr;
    std::shared_ptr<const Shot::Picture> picture;
  };
  std::unordered_map<const PhTextureResource *, Kept> pictures;
  // The sky, unrolled.
  std::shared_ptr<const Shot::Picture> skyOf;
  std::shared_ptr<const Shot::Picture> sky;

  // ── Of the shot being taken ────────────────────────────────────────────────
  Shot shot;
  uint32_t layers = 0xffffffffu;
  std::unordered_map<const PhMaterial3dResource *, int> made;

  void leaveOut(const std::string &what) { ++shot.leftOut[what]; }

  std::shared_ptr<const Shot::Picture> read(PhGpuTexture &texture);
  Shot::Map mapOf(const std::shared_ptr<PhTextureResource> &texture,
                  const PhUvPlacement &lies = {});
  int surfaceOf(const PhMaterial3dResource *material);
  Surface described(const PhMaterial3dResource &material);
  void takeMaps(const PhPbrMaterial3dResource &pbr, Surface &to);
  // The slots a mesh draws with, by what `materialAt` has for each.
  template <typename At>
  std::vector<int> surfacesFor(const PhMesh3d &mesh, const At &materialAt) {
    uint32_t slots = 1;
    for (const auto &part : mesh.subMeshes())
      slots = std::max(slots, part.materialSlotIndex + 1);
    std::vector<int> surfaces(slots);
    for (uint32_t slot = 0; slot < slots; ++slot)
      surfaces[slot] = surfaceOf(materialAt(slot));
    return surfaces;
  }

  void add(const PhNode3d &node, bool isSeen, PhComponent3d &component);
  void addMesh(const PhNode3d &node, bool isSeen,
               const PhMeshRendererComponent3d &renderer);
  void addCopies(const PhNode3d &node, bool isSeen,
                 const PhMeshCopiesComponent3d &copies);
  void addFur(const PhNode3d &node, bool isSeen, const PhFurComponent3d &fur);
  void addSmoke(const PhNode3d &node, bool isSeen,
                const PhVolumeFieldComponent3d &field);
  void addWater(const PhNode3d &node, bool isSeen,
                PhWaterSurfaceComponent3d &water);
  void addSlopes(const PhWaterSurfaceComponent3d &water, Surface &to);
  void addSolid(const PhNode3d &node, bool isSeen,
                const PhSolidComponent3d &solid);
  void addParticles(const PhNode3d &node, bool isSeen,
                    PhParticleComponent3d &particles);
  void addLight(const PhLightSource3d &source, float exposure);
  void addSky(PhScene3d &scene, const PhEnvironmentComponent3d *sky,
              const PhCameraComponent3d &camera);
};

// ── Pictures ─────────────────────────────────────────────────────────────────

// Through a blit, whatever it is made of: blocks, one channel, halves.
std::shared_ptr<const Shot::Picture>
PhSceneShots3d::Impl::read(PhGpuTexture &texture) {
  PhGpuDevice *device = gpu();
  if (!device || texture.width() == 0 || texture.height() == 0)
    return nullptr;
  auto picture = std::make_shared<Shot::Picture>();
  picture->isLight = phHoldsLinearLight(texture.format());
  picture->width = static_cast<int>(texture.width());
  picture->height = static_cast<int>(texture.height());
  auto plain = device->newTexture();
  plain->setFormat(picture->isLight ? PhGpuTextureFormat::RGBA16F
                                    : PhGpuTextureFormat::RGBA8);
  plain->setSize(texture.width(), texture.height());
  plain->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  auto commands = plain->create() ? device->acquireCommandBuffer() : nullptr;
  if (!commands)
    return nullptr;
  commands->blitTexture(texture, *plain, 0, 0, picture->width, picture->height,
                        PhColor(0.0f, 0.0f, 0.0f, 0.0f));
  picture->pixels.resize(size_t(picture->width) * size_t(picture->height) *
                         (picture->isLight ? 8 : 4));
  return plain->download(*commands, picture->pixels.data()) ? picture : nullptr;
}

Shot::Map
PhSceneShots3d::Impl::mapOf(const std::shared_ptr<PhTextureResource> &texture,
                            const PhUvPlacement &lies) {
  Shot::Map map;
  if (!texture)
    return map;
  PhGpuTexture *drawn = texture->isGpuReady() ? texture->gpuTexture() : nullptr;
  if (!drawn) {
    leaveOut("picture that is not loaded");
    return map;
  }
  Kept &kept = pictures[texture.get()];
  if (kept.of.lock() != texture || kept.version != texture->version() ||
      kept.texture != drawn || texture->isLive() || !kept.picture)
    kept = {texture, texture->version(), drawn, read(*drawn)};
  map.picture = kept.picture;
  map.lies = lies;
  map.wrapU = texture->wrapU();
  map.wrapV = texture->wrapV();
  return map;
}

// ── Surfaces ─────────────────────────────────────────────────────────────────

int PhSceneShots3d::Impl::surfaceOf(const PhMaterial3dResource *material) {
  const auto [at, isNew] =
      made.emplace(material, static_cast<int>(shot.surfaces.size()));
  if (isNew)
    shot.surfaces.push_back(material ? described(*material) : Surface());
  return at->second;
}

void PhSceneShots3d::Impl::takeMaps(const PhPbrMaterial3dResource &pbr,
                                    Surface &to) {
  const auto take = [&](PhPbrMap which, const PhRef<PhTextureResource> &map) {
    to.map(which) = mapOf(map.shared(), pbr.placementOf(which));
  };
  take(PhPbrMap::BaseColor, pbr.baseColorMap());
  take(PhPbrMap::Normal, pbr.normalMap());
  take(PhPbrMap::EmissionColor, pbr.emissionColorMap());
  take(PhPbrMap::MetalnessRoughness, pbr.metalnessRoughnessMap());
  take(PhPbrMap::SpecularRoughnessAnisotropy,
       pbr.specularRoughnessAnisotropyMap());
  take(PhPbrMap::FuzzColor, pbr.fuzzColorMap());
  take(PhPbrMap::FuzzRoughness, pbr.fuzzRoughnessMap());
  take(PhPbrMap::CoatWeight, pbr.coatWeightMap());
  take(PhPbrMap::CoatRoughness, pbr.coatRoughnessMap());
  take(PhPbrMap::CoatNormal, pbr.coatNormalMap());
}

Surface PhSceneShots3d::Impl::described(const PhMaterial3dResource &material) {
  Surface to;
  to.name = material.name();
  if (const auto *surface =
          dynamic_cast<const PhSurfaceMaterial3dResource *>(&material)) {
    to.isBlended = surface->transparent();
    to.alphaCutoff = surface->alphaCutoff();
    to.addsLight = surface->additive();
    to.isDoubleSided = surface->doubleSided();
    if (surface->blendMode() != PhSurfaceMaterial3dResource::BlendMode::Normal)
      leaveOut("way a material multiplies or screens what is behind it");
  }
  if (const auto *pbr =
          dynamic_cast<const PhPbrMaterial3dResource *>(&material)) {
    to.baseColor = pbr->baseColor();
    to.baseDiffuseRoughness = pbr->baseDiffuseRoughness();
    to.metalness = pbr->baseMetalness();
    to.specularWeight = pbr->specularWeight();
    to.specularColor = pbr->specularColor();
    to.specularRoughness = pbr->specularRoughness();
    to.specularIor = pbr->specularIor();
    to.anisotropy = pbr->specularRoughnessAnisotropy();
    to.tangentRotation = pbr->geometryTangentRotation();
    to.coatWeight = pbr->coatWeight();
    to.coatColor = pbr->coatColor();
    to.coatRoughness = pbr->coatRoughness();
    to.coatIor = pbr->coatIor();
    to.fuzzWeight = pbr->fuzzWeight();
    to.fuzzColor = pbr->fuzzColor();
    to.fuzzRoughness = pbr->fuzzRoughness();
    to.transmissionWeight = pbr->transmissionWeight();
    to.transmissionColor = pbr->transmissionColor();
    to.transmissionDepth = pbr->transmissionDepth();
    // A pane that moves nothing behind it is one in all but name.
    to.isThin = pbr->geometryThinWalled();
    to.subsurfaceWeight = pbr->subsurfaceWeight();
    to.subsurfaceColor = pbr->subsurfaceColor();
    const PhColor share = pbr->subsurfaceRadiusScale();
    const float radius = pbr->subsurfaceRadius();
    to.subsurfaceRadius = {radius * share.r, radius * share.g,
                           radius * share.b};
    to.subsurfaceAnisotropy = pbr->subsurfaceScatterAnisotropy();
    to.thinFilmThickness =
        pbr->thinFilmWeight() > 0.0f ? pbr->thinFilmThickness() : 0.0f;
    to.thinFilmIor = pbr->thinFilmIor();
    to.emission = times(pbr->emissionColor(), pbr->emissionLuminance());
    takeMaps(*pbr, to);
    if (pbr->specularRetroreflection() > 0.0f)
      leaveOut("light a material sends back to where it came from");
  } else if (const auto *lit =
                 dynamic_cast<const PhLitMaterial3dResource *>(&material)) {
    to.baseColor = lit->baseColor();
    // What a highlight this tight is as a roughness.
    to.specularRoughness = std::pow(2.0f / (lit->shininess() + 2.0f), 0.25f);
    to.emission = times(lit->emissionColor(), lit->emissionLuminance());
    const PhUvPlacement lies{lit->uvScale()};
    to.map(PhPbrMap::BaseColor) = mapOf(lit->baseColorMap().shared(), lies);
    to.map(PhPbrMap::Normal) = mapOf(lit->normalMap().shared(), lies);
    to.map(PhPbrMap::EmissionColor) =
        mapOf(lit->emissionColorMap().shared(), lies);
  } else if (const auto *unlit =
                 dynamic_cast<const PhUnlitMaterial3dResource *>(&material)) {
    to.kind = Surface::Kind::Glowing;
    // As it is seen on a display.
    to.emission = lightOf(unlit->baseColor());
    to.baseColor = PhColor(0.0f, 0.0f, 0.0f, unlit->baseColor().a);
    to.map(PhPbrMap::EmissionColor) = mapOf(unlit->baseColorMap().shared());
  } else if (dynamic_cast<const PhHoldoutMaterial3dResource *>(&material)) {
    to.kind = Surface::Kind::Holdout;
  } else if (dynamic_cast<const PhShadowCatcherMaterial3dResource *>(
                 &material)) {
    to.kind = Surface::Kind::ShadowCatcher;
  } else {
    const PhTypeInfo *type = material.typeInfo();
    leaveOut((type ? type->name() : std::string("material of its own kind")) +
             ", shown as plain grey");
  }
  return to;
}

// ── What there is to see ─────────────────────────────────────────────────────

void PhSceneShots3d::Impl::add(const PhNode3d &node, bool isSeen,
                               PhComponent3d &component) {
  if (const auto *mesh =
          dynamic_cast<const PhMeshRendererComponent3d *>(&component))
    return addMesh(node, isSeen, *mesh);
  if (const auto *copies =
          dynamic_cast<const PhMeshCopiesComponent3d *>(&component))
    return addCopies(node, isSeen, *copies);
  if (const auto *fur = dynamic_cast<const PhFurComponent3d *>(&component))
    return addFur(node, isSeen, *fur);
  if (const auto *smoke =
          dynamic_cast<const PhVolumeFieldComponent3d *>(&component))
    return addSmoke(node, isSeen, *smoke);
  if (auto *water = dynamic_cast<PhWaterSurfaceComponent3d *>(&component))
    return addWater(node, isSeen, *water);
  if (const auto *solid = dynamic_cast<const PhSolidComponent3d *>(&component))
    return addSolid(node, isSeen, *solid);
  if (auto *particles = dynamic_cast<PhParticleComponent3d *>(&component))
    return addParticles(node, isSeen, *particles);
  // Lights and the sky have their own turn; what draws nothing has none.
  if (dynamic_cast<const PhLightComponent3d *>(&component) ||
      dynamic_cast<const PhGridRendererComponent3d *>(&component))
    return;
  const PhTypeInfo *type = component.typeInfo();
  if (isSeen && component.answersTo(PhNode::Pass::Draw))
    leaveOut(type ? type->name() : std::string("component"));
}

void PhSceneShots3d::Impl::addMesh(const PhNode3d &node, bool isSeen,
                                   const PhMeshRendererComponent3d &renderer) {
  const auto *shape = node.getComponent<PhMeshComponent3d>();
  const PhMesh3dResource *drawn =
      shape && shape->isEnabled() ? shape->drawnMesh() : nullptr;
  auto mesh = drawn ? drawn->mesh() : nullptr;
  if (!mesh || !mesh->isValid() || (!isSeen && !renderer.castShadows()))
    return;
  if (mesh->topology() != PhMesh3d::Topology::Triangles) {
    leaveOut("mesh of lines");
    return;
  }
  std::vector<std::shared_ptr<PhMaterial3dResource>> materials;
  renderer.drawnMaterials(materials);
  Shot::Thing thing;
  thing.name = node.name();
  thing.surfaces = surfacesFor(*mesh, [&](uint32_t slot) {
    return slot < materials.size() ? materials[slot].get() : nullptr;
  });
  thing.mesh = std::move(mesh);
  thing.places.push_back({node.worldMatrix(), {1.0f, 1.0f, 1.0f, 1.0f}});
  thing.isSeen = isSeen;
  thing.castsShadows = renderer.castShadows();
  shot.things.push_back(std::move(thing));
}

void PhSceneShots3d::Impl::addCopies(const PhNode3d &node, bool isSeen,
                                     const PhMeshCopiesComponent3d &copies) {
  if (!isSeen && !copies.castShadows())
    return;
  copies.eachDrawn([&](const PhMeshCopiesComponent3d::DrawnPart &part) {
    auto mesh = part.mesh.mesh();
    if (!mesh || !mesh->isValid() ||
        mesh->topology() != PhMesh3d::Topology::Triangles)
      return;
    Shot::Thing thing;
    thing.name = node.name();
    std::vector<uint32_t> numbers;
    thing.places = placesIn(part.placements, &numbers);
    if (thing.places.empty())
      return;
    thing.surfaces = surfacesFor(*mesh, part.materialAt);
    thing.isSeen = isSeen;
    thing.castsShadows = copies.castShadows();
    if (!part.poses || part.placements.joints == 0) {
      thing.mesh = std::move(mesh);
      shot.things.push_back(std::move(thing));
      return;
    }
    // Each bent by itself is a mesh of its own. Of too many, those nearest in
    // what they play share one.
    const size_t most = std::max<size_t>(
        kMostBent / std::max<size_t>(mesh->vertexCount(), 1), 1);
    const size_t each = (thing.places.size() + most - 1) / most;
    std::vector<uint32_t> order(thing.places.size());
    std::iota(order.begin(), order.end(), 0u);
    const auto playsOf = [&](uint32_t i) {
      const PhPoseMix &mix = part.poses->mixOf(numbers[i]);
      const auto &main =
          *std::ranges::max_element(mix, {}, &PhPosePlay::weight);
      return std::pair(main.clip, main.time);
    };
    if (each > 1)
      std::ranges::sort(order, {}, playsOf);
    for (size_t first = 0; first < order.size(); first += each) {
      const size_t end = std::min(first + each, order.size());
      Shot::Thing bent;
      bent.name = thing.name;
      bent.surfaces = thing.surfaces;
      bent.isSeen = thing.isSeen;
      bent.castsShadows = thing.castsShadows;
      const auto palette =
          part.poses->paletteOf(numbers[order[(first + end) / 2]]);
      bent.mesh = phBendMesh(*mesh, part.poses->poses()->influences, palette);
      for (size_t i = first; i < end; ++i)
        bent.places.push_back(thing.places[order[i]]);
      shot.things.push_back(std::move(bent));
    }
  });
}

void PhSceneShots3d::Impl::addFur(const PhNode3d &node, bool isSeen,
                                  const PhFurComponent3d &fur) {
  const PhFur &grown = fur.fur();
  const uint32_t each = grown.pointCount();
  const auto points = grown.readPoints();
  const auto strands = grown.readStrands();
  if (each < 2 || points.size() < strands.size() * each ||
      (!isSeen && !fur.castShadows()))
    return;
  Shot::Strands to;
  to.name = node.name();
  to.pointsOfEach = each;
  to.look = fur.look();
  to.isSeen = isSeen;
  to.castsShadows = fur.castShadows();
  to.points.reserve(strands.size() * each);
  for (size_t i = 0; i < strands.size(); ++i) {
    const PhFur::Strand &strand = strands[i];
    if (!(strand.length > 0.0f))
      continue;
    for (uint32_t k = 0; k < each; ++k) {
      const PhVector4f &at = points[i * each + k];
      const float along = static_cast<float>(k) / static_cast<float>(each - 1);
      to.points.emplace_back(at.x(), at.y(), at.z(),
                             fur.width() *
                                 std::lerp(1.0f, fur.tipWidth(), along));
    }
    const auto part = [&](int shift) {
      return static_cast<float>((strand.color >> shift) & 0xffu) *
             (2.0f / 255.0f);
    };
    to.colors.emplace_back(part(0), part(8), part(16));
  }
  if (!to.colors.empty())
    shot.strands.push_back(std::move(to));
}

void PhSceneShots3d::Impl::addSmoke(const PhNode3d &node, bool isSeen,
                                    const PhVolumeFieldComponent3d &field) {
  PhGpuTexture *smoke = field.shownSmoke();
  PhGpuDevice *device = gpu();
  if (!smoke || !device || (!isSeen && !field.castShadows()))
    return;
  const auto read = [&](PhGpuTexture &texture, std::array<uint32_t, 3> &cells) {
    cells = {texture.width(), texture.height(), texture.depthOrLayers()};
    const size_t count = size_t{cells[0]} * cells[1] * cells[2];
    std::vector<std::array<float, 4>> values;
    auto commands = device->acquireCommandBuffer();
    if (!commands)
      return values;
    std::vector<uint8_t> bytes(count * phTexelBytes(texture.format()));
    if (!texture.download(*commands, bytes.data()))
      return values;
    values.resize(count);
    if (texture.format() == PhGpuTextureFormat::RGBA32F) {
      std::memcpy(values.data(), bytes.data(), bytes.size());
      return values;
    }
    if (texture.format() != PhGpuTextureFormat::RGBA16F)
      return std::vector<std::array<float, 4>>();
    for (size_t i = 0; i < count; ++i) {
      std::array<uint16_t, 4> halves;
      std::memcpy(halves.data(), bytes.data() + i * 8, 8);
      for (size_t k = 0; k < 4; ++k)
        values[i][k] = phHalfToFloat(halves[k]);
    }
    return values;
  };
  const PhVolumeDraw box = field.drawnBox();
  Shot::Smoke to;
  to.name = node.name();
  to.smoke = read(*smoke, to.cells);
  if (to.smoke.empty()) {
    leaveOut("smoke that could not be read back");
    return;
  }
  to.toWorld = box.world;
  to.size = box.size;
  to.look = box.look;
  to.isSeen = isSeen;
  to.castsShadows = field.castShadows();
  // Thinner by the box's sides.
  if (box.edgeSoftness > 0.0f) {
    size_t i = 0;
    for (uint32_t z = 0; z < to.cells[2]; ++z)
      for (uint32_t y = 0; y < to.cells[1]; ++y)
        for (uint32_t x = 0; x < to.cells[0]; ++x, ++i) {
          const uint32_t at[3] = {x, y, z};
          float edge = 1.0f;
          for (int axis = 0; axis < 3; ++axis) {
            const float along =
                (float(at[axis]) + 0.5f) / float(to.cells[axis]);
            const float metres = std::min(along, 1.0f - along) * to.size[axis];
            const float much =
                std::clamp(metres / box.edgeSoftness, 0.0f, 1.0f);
            edge *= much * much * (3.0f - 2.0f * much);
          }
          for (float &value : to.smoke[i])
            value *= edge;
        }
  }
  // Its warmth, as finely as the smoke has cells.
  if (to.look.flame > 0.0f && box.flow) {
    std::array<uint32_t, 3> cells{};
    const auto flow = read(*box.flow, cells);
    if (!flow.empty()) {
      to.heat.resize(to.smoke.size());
      size_t i = 0;
      for (uint32_t z = 0; z < to.cells[2]; ++z)
        for (uint32_t y = 0; y < to.cells[1]; ++y)
          for (uint32_t x = 0; x < to.cells[0]; ++x, ++i) {
            const uint32_t at[3] = {x, y, z};
            std::array<uint32_t, 3> low{}, high{};
            std::array<float, 3> share{};
            for (size_t axis = 0; axis < 3; ++axis) {
              const float along = (float(at[axis]) + 0.5f) *
                                      float(box.flowCells[axis]) /
                                      float(to.cells[axis]) -
                                  0.5f;
              const float most = float(box.flowCells[axis] - 1);
              const float held = std::clamp(along, 0.0f, most);
              low[axis] = static_cast<uint32_t>(held);
              high[axis] = std::min(low[axis] + 1, box.flowCells[axis] - 1);
              share[axis] = held - float(low[axis]);
            }
            float heat = 0.0f;
            for (uint32_t corner = 0; corner < 8; ++corner) {
              float much = 1.0f;
              uint32_t place[3];
              for (uint32_t axis = 0; axis < 3; ++axis) {
                const bool far = ((corner >> axis) & 1u) != 0;
                place[axis] = far ? high[axis] : low[axis];
                much *= far ? share[axis] : 1.0f - share[axis];
              }
              heat += much *
                      flow[(size_t{place[2]} * cells[1] + place[1]) * cells[0] +
                           place[0]][3];
            }
            to.heat[i] = heat;
          }
    }
  }
  if (to.look.detail > 0.0f)
    leaveOut("small lumps of smoke");
  shot.smokes.push_back(std::move(to));
}

void PhSceneShots3d::Impl::addSlopes(const PhWaterSurfaceComponent3d &water,
                                     Surface &to) {
  const auto add = [&](PhGpuTexture *texture, const PhVector2f &size,
                       float middle, size_t from, PhTextureWrap wrap) {
    const auto drawn = texture ? read(*texture) : nullptr;
    if (!drawn || !drawn->isLight)
      return;
    auto steep = std::make_shared<Shot::Picture>(*drawn);
    // The two of them, wherever they are in it.
    constexpr size_t kHalf = sizeof(uint16_t);
    for (size_t at = 0; at + 4 * kHalf <= steep->pixels.size(); at += 4 * kHalf)
      std::memmove(steep->pixels.data() + at,
                   steep->pixels.data() + at + from * kHalf, 2 * kHalf);
    Shot::Map map;
    map.picture = std::move(steep);
    map.lies.scale = {1.0f / size.x(), 1.0f / size.y()};
    map.lies.offset = {middle, middle};
    map.wrapU = map.wrapV = wrap;
    to.slopes.push_back(std::move(map));
  };
  const PhWaterWaves &waves = water.playback().waves();
  if (waves.isAny())
    for (size_t tile = 0; tile < PhWaterWaves::Tiles; ++tile)
      add(waves.slope(tile), {waves.sides()[tile], waves.sides()[tile]}, 0.0f,
          0, PhTextureWrap::Repeat);
  add(water.playback().ripples().shown(), water.ripples().size, 0.5f, 1,
      PhTextureWrap::ClampToEdge);
}

void PhSceneShots3d::Impl::addWater(const PhNode3d &node, bool isSeen,
                                    PhWaterSurfaceComponent3d &water) {
  if (!isSeen)
    return;
  auto vertices = water.mesh().read();
  const uint32_t side = water.mesh().corners();
  if (vertices.size() < size_t{side} * side || side < 2)
    return;
  std::vector<uint32_t> indices;
  indices.reserve(size_t{side - 1} * (side - 1) * 6);
  for (uint32_t z = 0; z + 1 < side; ++z)
    for (uint32_t x = 0; x + 1 < side; ++x) {
      const uint32_t at = z * side + x;
      for (const uint32_t corner :
           {at, at + side, at + 1, at + 1, at + side, at + side + 1})
        indices.push_back(corner);
    }
  Shot::Thing thing;
  thing.name = node.name();
  thing.mesh = meshOf(std::move(vertices), indices);
  thing.places.push_back({node.worldMatrix(), {1.0f, 1.0f, 1.0f, 1.0f}});
  // Light goes through it, if bent.
  thing.castsShadows = false;
  if (const auto material = water.material()) {
    thing.surfaces = {surfaceOf(material.get())};
  } else {
    const auto &look = water.look();
    Surface surface;
    surface.name = node.name();
    surface.transmissionWeight = 1.0f;
    surface.specularIor = 1.33f;
    surface.specularRoughness = look.roughness;
    surface.waterColor = lightOf(look.color);
    surface.transmissionDepth = std::max(look.clarity, 1e-3f);
    surface.isWater = true;
    addSlopes(water, surface);
    thing.surfaces = {static_cast<int>(shot.surfaces.size())};
    shot.surfaces.push_back(std::move(surface));
    if (look.foam > 0.0f)
      leaveOut("foam on water");
  }
  shot.things.push_back(std::move(thing));
}

void PhSceneShots3d::Impl::addSolid(const PhNode3d &node, bool isSeen,
                                    const PhSolidComponent3d &solid) {
  if (!isSeen && !solid.castShadows())
    return;
  const auto measured = solid.measured();
  const PhDistanceField *field = measured.field.get();
  if (!field)
    return;
  const auto at = [&](const PhVector3f &place) {
    return -static_cast<double>(field->at(place));
  };
  const PhVector3f size(Eigen::Vector3f(2.0f * measured.half.toEigen()));
  const int cells = 128;
  const auto mesh = PhMeshRebuild::surfaceOf(
      at, size, size.toEigen().maxCoeff() / float(cells), cells);
  if (!mesh || mesh->indexCount() == 0)
    return;
  Shot::Thing thing;
  thing.name = node.name();
  thing.mesh = mesh;
  thing.surfaces = {surfaceOf(nullptr)};
  thing.places.push_back({measured.frame, {1.0f, 1.0f, 1.0f, 1.0f}});
  thing.isSeen = isSeen;
  thing.castsShadows = solid.castShadows();
  shot.things.push_back(std::move(thing));
  leaveOut("colours of a solid, shown as plain grey");
}

void PhSceneShots3d::Impl::addParticles(const PhNode3d &node, bool isSeen,
                                        PhParticleComponent3d &particles) {
  if (!particles.drawn() || (!isSeen && !particles.castShadows()))
    return;
  const auto made = particles.madeOf();
  if (!made.material) {
    if (isSeen && particles.placed())
      leaveOut("particles that are pictures or bands");
    return;
  }
  Shot::Thing thing;
  thing.name = node.name();
  thing.isSeen = isSeen;
  thing.castsShadows = particles.castShadows();
  if (made.mesh) {
    auto mesh = made.mesh->mesh();
    if (!mesh || !mesh->isValid())
      return;
    thing.places = placesIn(made.placements);
    thing.surfaces =
        surfacesFor(*mesh, [&](uint32_t) { return made.material.get(); });
    thing.mesh = std::move(mesh);
  } else {
    auto vertices = made.liquid->read();
    std::vector<uint32_t> indices;
    for (uint32_t face = 0; face + 3 < vertices.size(); face += 4)
      for (const uint32_t corner : {0u, 1u, 2u, 0u, 2u, 3u})
        indices.push_back(face + corner);
    if (indices.empty())
      return;
    thing.mesh = meshOf(std::move(vertices), indices);
    thing.surfaces = {surfaceOf(made.material.get())};
    thing.places.push_back({made.toWorld, {1.0f, 1.0f, 1.0f, 1.0f}});
  }
  if (!thing.places.empty())
    shot.things.push_back(std::move(thing));
}

// ── What lights it ───────────────────────────────────────────────────────────

void PhSceneShots3d::Impl::addLight(const PhLightSource3d &source,
                                    float exposure) {
  const auto *light = dynamic_cast<const PhLightComponent3d *>(&source);
  if (!light) {
    const PhTypeInfo *type = source.typeInfo();
    leaveOut(type ? type->name() : std::string("source of light"));
    return;
  }
  Shot::Light to;
  if (!light->getLightData(to.light))
    return;
  if (to.light.isInUnits)
    to.light.intensity *= exposure;
  if (to.light.affects != 0xffffffffu)
    leaveOut("light kept from some of the layers, shown on all");
  to.name = light->node()->name();
  to.castsShadows = light->castShadows();
  if (to.light.kind == PhLightKind::Rectangle ||
      to.light.kind == PhLightKind::Disk)
    to.picture = mapOf(light->texture().shared());
  shot.lights.push_back(std::move(to));
}

void PhSceneShots3d::Impl::addSky(PhScene3d &scene,
                                  const PhEnvironmentComponent3d *environment,
                                  const PhCameraComponent3d &camera) {
  PhEnvironmentRenderData data;
  if (!environment || !environment->getRenderData(data)) {
    shot.sky.color = scene.ambientLight();
    return;
  }
  const float strength =
      data.intensity * (data.isInUnits ? camera.exposureScale() : 1.0f);
  shot.sky.color = times(data.tint, strength);
  shot.sky.turned = data.rotation;
  shot.sky.lights = data.lightingIntensity;
  shot.sky.isSeen =
      data.showBackground && (environment->node()->shownLayers() & layers) != 0;
  shot.sky.picture = mapOf(environment->texture().shared());
  if (shot.sky.picture && data.layout != PhEnvironmentLayout::Equirectangular) {
    if (skyOf != shot.sky.picture.picture) {
      skyOf = shot.sky.picture.picture;
      sky = unrolled(*skyOf, data.layout);
    }
    shot.sky.picture.picture = sky;
  }
}

// ── Taking one ───────────────────────────────────────────────────────────────

namespace {
// The lens of `camera` and what its picture shows, from `viewProjection`.
Shot::Camera cameraOf(const PhCameraComponent3d &camera,
                      const PhMatrix4f &viewProjection,
                      const PhPostEffects &effects) {
  Shot::Camera to;
  const PhMatrix4f stands = camera.viewMatrix().inverse();
  to.position = column(stands, 3);
  to.right = PhVector3f(column(stands, 0).normalized());
  to.up = PhVector3f(column(stands, 1).normalized());
  // What a view matrix calls its third is the way back.
  to.ahead = PhVector3f(column(stands, 2).normalized() * -1.0f);
  const PhMatrix4f projection = camera.projectionMatrix();
  to.isOrthographic = projection(3, 3) != 0.0f;
  to.nearest = camera.nearPlane();
  to.farthest = camera.farPlane();
  const Eigen::Matrix4f back = viewProjection.toEigen().inverse();
  const auto seenAt = [&](float x, float y) {
    const Eigen::Vector4f far = back * Eigen::Vector4f(x, y, 0.5f, 1.0f);
    const Eigen::Vector3f off = far.head<3>() / far.w() - to.position.toEigen();
    const float depth = to.isOrthographic ? 1.0f : off.dot(to.ahead.toEigen());
    return std::pair(off.dot(to.right.toEigen()) / depth,
                     off.dot(to.up.toEigen()) / depth);
  };
  std::tie(to.left, to.bottom) = seenAt(-1.0f, -1.0f);
  std::tie(to.rightSide, to.top) = seenAt(1.0f, 1.0f);

  // The thin lens of PhDepthOfField.
  if (effects.depthOfField && !to.isOrthographic) {
    const PhDepthOfFieldSettings &settings = *effects.depthOfField;
    float metres = settings.distance, number = settings.aperture;
    if (settings.useLens && camera.focusDistance() > 0.0f)
      metres = camera.focusDistance();
    if (settings.useLens && camera.aperture() > 0.0f)
      number = camera.aperture();
    if (settings.point)
      metres = (settings.point->toEigen() - to.position.toEigen())
                   .dot(to.ahead.toEigen());
    const float focal =
        settings.sensorHeight * 0.0005f * std::abs(projection(1, 1));
    to.focus = std::max(metres, focal * 1.01f);
    to.apertureRadius = focal / (2.0f * std::max(number, 0.01f));
    to.bokehAspect = settings.bokehAspect;
  }
  return to;
}
} // namespace

PhSceneShots3d::PhSceneShots3d() : _impl(std::make_unique<Impl>()) {}
PhSceneShots3d::~PhSceneShots3d() = default;

PhSceneShot PhSceneShots3d::take(PhScene3d &scene,
                                 const PhCameraComponent3d &camera,
                                 const PhMatrix4f &viewProjection, int width,
                                 int height, const PhPostEffects &effects) {
  Impl &taken = *_impl;
  taken.shot = {};
  taken.made.clear();
  taken.layers = camera.cullingMask();
  std::erase_if(taken.pictures,
                [](const auto &each) { return each.second.of.expired(); });
  PhSceneShot &shot = taken.shot;
  shot.width = width;
  shot.height = height;
  shot.camera = cameraOf(camera, viewProjection, effects);
  const float exposure = camera.exposureScale();

  const PhEnvironmentComponent3d *sky = nullptr;
  PhSceneWalks3d::eachShown(scene.rootNode(), [&](PhNode3d &node, uint32_t in) {
    if (node.hasFlag(PhNodeFlag::EditorOnly) ||
        !PhVisibleRangeComponent3d::shows(node, shot.camera.position))
      return false;
    PhSceneWalks3d::eachEnabledOn(node, [&](PhComponent3d &component) {
      if (component.hasFlag(PhComponentFlag::EditorOnly))
        return;
      const bool isSeen = (in & taken.layers) != 0;
      if (const auto *light = dynamic_cast<PhLightSource3d *>(&component))
        return taken.addLight(*light, exposure);
      if (const auto *environment =
              dynamic_cast<PhEnvironmentComponent3d *>(&component)) {
        if (!sky)
          sky = environment;
        return;
      }
      if (const auto *fog = dynamic_cast<PhFogComponent3d *>(&component)) {
        if (isSeen && fog->density() > 0.0f)
          taken.leaveOut("fog");
        return;
      }
      if (dynamic_cast<PhDecalComponent3d *>(&component)) {
        if (isSeen)
          taken.leaveOut("decal");
        return;
      }
      taken.add(node, isSeen, component);
    });
    return true;
  });
  taken.addSky(scene, sky, camera);
  return std::move(shot);
}
