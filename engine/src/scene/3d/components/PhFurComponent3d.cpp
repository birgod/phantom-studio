#include "scene/3d/components/PhFurComponent3d.hpp"

#include "core/PhHash.hpp"
#include "core/PhMesh3d.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhMeshMotion.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhParticleSurroundings3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"
#include "scene/3d/components/PhMorphTargetsComponent3d.hpp"
#include "scene/3d/components/PhMovingMeshComponent3d.hpp"
#include "scene/3d/components/PhSkinComponent3d.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

#include <Eigen/Dense>

namespace {

uint64_t hashOf(const PhByteArray &bytes) {
  return std::hash<std::string_view>{}(std::string_view(
      reinterpret_cast<const char *>(bytes.data()), bytes.size()));
}

// Metres that one of a node's units is, taken all ways together.
float unitOf(const PhMatrix4f &world) {
  const float all =
      std::abs(world.toEigen().topLeftCorner<3, 3>().determinant());
  return std::isfinite(all) && all > 0.0f ? std::cbrt(all) : 1.0f;
}

// The lines of a mesh, in the space `to` takes them to: its pieces, put
// together where one goes on from the last.
PhFurRoots::Lines linesOf(const PhMesh3d &mesh, const PhMatrix4f &to) {
  PhFurRoots::Lines lines;
  if (mesh.topology() != PhMesh3d::Topology::Lines)
    return lines;
  const auto vertices = mesh.vertices();
  const auto *indices =
      reinterpret_cast<const uint32_t *>(mesh.indexData().data());
  const Eigen::Affine3f place(to.toEigen());
  constexpr uint32_t kNone = ~0u;
  uint32_t last = kNone;
  for (uint32_t i = 0; i + 1 < mesh.indexCount(); i += 2) {
    const uint32_t a = indices[i], b = indices[i + 1];
    if (a >= vertices.size() || b >= vertices.size()) {
      last = kNone;
      continue;
    }
    const auto at = [&](uint32_t vertex) {
      return PhVector3f(
          Eigen::Vector3f(place * vertices[vertex].position.toEigen()));
    };
    if (a != last)
      lines.push_back({at(a)});
    lines.back().push_back(at(b));
    last = b;
  }
  return lines;
}

// The mesh of `node` as its joints and its modifiers have it now, whichever
// of them and the fur is listed first.
void bringUpToDate(const PhNode3d &node) {
  const auto modifiers = node.getComponents<PhMeshModifierComponent3d>();
  if (std::ranges::any_of(modifiers,
                          [](const auto *each) { return each->isEnabled(); }))
    PhMeshModifierComponent3d::meshNow(node); // those below with it
  else if (auto *moving = node.getComponent<PhMovingMeshComponent3d>();
           moving && moving->isEnabled())
    moving->move();
  else if (auto *skin = node.getComponent<PhSkinComponent3d>();
           skin && skin->isEnabled())
    skin->deform();
  else if (auto *morphs = node.getComponent<PhMorphTargetsComponent3d>();
           morphs && morphs->isEnabled())
    morphs->morph();
}

const PhMesh3dResource *linesShownBy(const PhNode3d *node) {
  const auto *shape = node ? node->getComponent<PhMeshComponent3d>() : nullptr;
  return shape ? shape->drawnMesh() : nullptr;
}

} // namespace

PhFurComponent3d::PhFurComponent3d() { _swing.isOn = true; }
PhFurComponent3d::~PhFurComponent3d() = default;

void PhFurComponent3d::setWidth(float metres) {
  set(_width, std::max(metres, 1e-6f), "width");
}
void PhFurComponent3d::setTipWidth(float share) {
  set(_tipWidth, std::clamp(share, 0.0f, 1.0f), "tipWidth");
}
void PhFurComponent3d::setLeastPixels(float pixels) {
  set(_leastPixels, std::clamp(pixels, 0.1f, 10.0f), "leastPixels");
}
void PhFurComponent3d::setGuides(PhRef<PhNode3d> node) {
  if (_guides.get() == node.get())
    return;
  _guides = std::move(node);
  _grown = {};
  notifyPropertyChanged("guides");
}
PhRef<PhTextureResource> PhFurComponent3d::lengthMap() const {
  return _lengthMap;
}
void PhFurComponent3d::setLengthMap(PhRef<PhTextureResource> map) {
  if (_lengthMap.shared() == map.shared())
    return;
  _lengthMap = std::move(map);
  ++_mapsVersion;
  notifyPropertyChanged("lengthMap");
}
PhRef<PhTextureResource> PhFurComponent3d::colorMap() const {
  return _colorMap;
}
void PhFurComponent3d::setColorMap(PhRef<PhTextureResource> map) {
  if (_colorMap.shared() == map.shared())
    return;
  _colorMap = std::move(map);
  ++_mapsVersion;
  notifyPropertyChanged("colorMap");
}
void PhFurComponent3d::setGravityScale(float times) {
  set(_gravityScale, times, "gravityScale");
}
void PhFurComponent3d::setForceMask(uint32_t mask) {
  set(_forceMask, mask, "forceMask");
}
void PhFurComponent3d::setCollisionMask(uint32_t mask) {
  set(_collisionMask, mask, "collisionMask");
}
void PhFurComponent3d::setCastShadows(bool casts) {
  set(_castShadows, casts, "castShadows");
}

void PhFurComponent3d::onStart() {
  PhComponent3d::onStart();
  _fur.rest();
  _passed = 0.0;
}

void PhFurComponent3d::onStop() {
  _fur.rest();
  _passed = 0.0;
  PhComponent3d::onStop();
}

void PhFurComponent3d::onUpdate(double deltaTime) {
  PhComponent3d::onUpdate(deltaTime);
  _passed += deltaTime;
}

bool PhFurComponent3d::hasLiveContent() const {
  return (_lengthMap && _lengthMap->isLive()) ||
         (_colorMap && _colorMap->isLive());
}

void PhFurComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  for (const auto *map : {&_lengthMap, &_colorMap}) {
    if (!*map)
      continue;
    PhTextureResource &texture = **map;
    texture.update();
    if (!texture.isGpuReady())
      texture.prepareGpuResources();
    if (texture.isLive())
      ++_mapsVersion;
  }
}

// The mesh as it rests: where it grows there it stays as that bends.
void PhFurComponent3d::grow(const std::shared_ptr<const PhMesh3d> &mesh) {
  const PhMatrix4f world = node()->worldMatrix();
  Grown wanted;
  wanted.groom = _groom;
  wanted.groom.unit = unitOf(world);
  wanted.groom.length = _groom.hang > 0.0f ? _style.length : 0.0f;
  std::shared_ptr<const PhMesh3d> lines;
  const PhNode3d *const drawn = _guides.get();
  if (const PhMesh3dResource *shown = linesShownBy(drawn)) {
    lines = shown->mesh();
    wanted.toMesh = world.inverse() * drawn->worldMatrix();
  }
  const auto isSame = [](const auto &kept, const auto &now) {
    return !kept.owner_before(now) && !now.owner_before(kept);
  };
  // As it is while it plays, with other numbers than the mesh's own.
  const bool isMeshSame = isSame(_grown.mesh, mesh);
  const auto isUnitSame = [&] {
    const float ratio = wanted.groom.unit / _grown.groom.unit;
    return std::abs(ratio - 1.0f) < 1e-4f;
  };
  Groom asWas = wanted.groom;
  asWas.unit = _grown.groom.unit;
  const bool isGroomSame = asWas == _grown.groom;
  const bool isAlike =
      isMeshSame && isUnitSame() && isSame(_grown.lines, lines) &&
      (!lines || _grown.toMesh.toEigen().isApprox(wanted.toMesh.toEigen()));
  if (_fur.roots() && isGroomSame && isAlike)
    return;
  wanted.mesh = mesh;
  wanted.lines = lines;
  wanted.vertices = uint32_t(mesh->vertices().size());
  wanted.triangles = isMeshSame ? _grown.triangles : hashOf(mesh->indexData());
  if (_fur.roots() && isGroomSame && isStarted() &&
      wanted.vertices == _grown.vertices &&
      wanted.triangles == _grown.triangles &&
      _grown.lines.expired() == !lines) {
    _grown.mesh = mesh;
    return;
  }
  const PhFurRoots::Lines along =
      lines ? linesOf(*lines, wanted.toMesh) : PhFurRoots::Lines();
  _hasNoLines = _guides && along.empty();
  _fur.setRoots(PhFurRoots::grow(*mesh, wanted.groom, along));
  _grown = std::move(wanted);
}

void PhFurComponent3d::lateUpdateContent() {
  PhComponent3d::lateUpdateContent();
  const double passed = std::exchange(_passed, 0.0);
  if (!node())
    return;
  bringUpToDate(*node());
  if (_guides)
    bringUpToDate(*_guides);
  const auto *shape = node()->getComponent<PhMeshComponent3d>();
  const PhMesh3dResource *const drawn = shape ? shape->renderMesh() : nullptr;
  PhMesh3dResource::View surface;
  PhFur::Skin skin;
  if (drawn) {
    surface = drawn->view();
    const PhMesh3dResource *rest = shape->mesh().get();
    if (!rest || rest->vertexCount() != drawn->vertexCount())
      rest = drawn;
    if (surface) {
      grow(rest->mesh());
      skin.vertices = surface.vertexBuffer();
      skin.layout = surface.vertexLayout();
      skin.version = drawn->version();
      skin.matrix = node()->worldMatrix();
      if (const PhAABB &box = drawn->localBounds(); box.isValid()) {
        const Eigen::Affine3f place(skin.matrix.toEigen());
        for (int i = 0; i < 8; ++i)
          skin.bounds.expand(PhVector3f(Eigen::Vector3f(
              place * Eigen::Vector3f((i & 1 ? box.max : box.min).x(),
                                      (i & 2 ? box.max : box.min).y(),
                                      (i & 4 ? box.max : box.min).z()))));
      }
    }
  }

  Swing swing = _swing;
  swing.isOn = _swing.isOn && isStarted();
  if (swing.isOn) {
    for (int i = 0; i < 3; ++i)
      swing.gravity[i] *= _gravityScale;
    swing.colliders =
        phCollidersNear(*node(), _collisionMask, PhMatrix4f::Identity());
    swing.forces = phForcesOn(*node(), _forceMask, PhMatrix4f::Identity());
    // For what they add up to not to depend on how the scene came to be.
    std::ranges::sort(swing.forces, {}, &PhParticleSystem::Force::id);
  }
  const auto mapOf = [&](const PhRef<PhTextureResource> &from) {
    PhFur::Map map;
    if (from && from->isGpuReady())
      map = {from->gpuTexture(), from->gpuSampler(), _mapsVersion};
    return map;
  };
  const bool isUpdated = _fur.update(skin, _style, swing, mapOf(_lengthMap),
                                     mapOf(_colorMap), contentTime(), passed);

  _bounds = _fur.bounds();
  _status.report(diagnostic(isUpdated));
}

PhDiagnostic PhFurComponent3d::diagnostic(bool isUpdated) const {
  if (!isUpdated)
    return PhDiagnostic::error("The GPU could not work out the fur.");
  const auto *shape = node()->getComponent<PhMeshComponent3d>();
  if (!shape || !shape->renderMesh())
    return PhDiagnostic::info("Put it beside the Mesh it is to grow on.");
  if (!_fur.roots())
    return PhDiagnostic::warning(
        _groom.materialSlot >= 0
            ? "The mesh has no surface with that Material Slot."
            : "The mesh has no surface to grow on.");
  if (_hasNoLines)
    return PhDiagnostic::warning(
        "The node of the Guides shows no lines: it lies as it is combed.");
  const size_t wanted = _fur.roots()->strands().size();
  if (const uint32_t count = _fur.strandCount(); count > 0 && count < wanted)
    return PhDiagnostic::warning(
        std::format("Only {} strands: more would be over {} points in all.",
                    count, PhFur::MostInAll));
  if (_fur.thickness(_width) < 0.7f)
    return PhDiagnostic::info(
        "It is thin, and the skin shows: more strands hide it, or wider or "
        "longer ones.");
  return PhDiagnostic::ok(std::format("{} strands that go as {} guides do.",
                                      wanted, _fur.roots()->guides().size()));
}

// ── Drawing ─────────────────────────────────────────────────────────────────

PhFur::View PhFurComponent3d::viewOf(const PhMatrix4f &viewProjection,
                                     float height) const {
  PhFur::View view;
  view.viewProjection = viewProjection;
  view.height = height;
  view.leastWidth = _leastPixels;
  view.width = _width;
  view.tip = _tipWidth;
  view.bounds = _bounds;
  return view;
}

void PhFurComponent3d::render3d(const PhRender3dContext &context) {
  // Of triangles a person looks at, its own are none.
  if (_fur.strandCount() == 0 || context.onlyScattering ||
      context.shadingMode == PhShadingMode::Wireframe)
    return;
  PhMaterialRenderContext drawn;
  drawn.mvp = drawn.viewProjection = context.viewProjection;
  drawn.cameraPosition = context.cameraPosition;
  drawn.time = context.time;
  drawn.fog = context.fog;
  drawn.lighting = context.lighting;
  drawn.shadingMode = context.shadingMode;
  drawn.sampleCount = context.sampleCount;
  drawn.viewport = context.viewport();
  _material.look = _look;
  _material.fur = &_fur;
  _material.view = viewOf(context.viewProjection, context.viewportHeight);
  if (_material.bind(context.commandBuffer, drawn))
    _fur.draw(context.commandBuffer, _material.view);
}

void PhFurComponent3d::renderDepth3d(const PhDepthRender3dContext &context) {
  if (_castShadows || context.forView || context.mark)
    _fur.drawDepth(context.commandBuffer,
                   viewOf(context.viewProjection, context.height));
}

uint64_t PhFurComponent3d::depthSignature() const {
  if (!_castShadows || _fur.strandCount() == 0)
    return 0;
  uint64_t signature = 0;
  PhHash::combine(signature, reinterpret_cast<uintptr_t>(this));
  PhHash::combine(signature, _fur.version());
  PhHash::combine(signature, _width);
  PhHash::combine(signature, _tipWidth);
  PhHash::combine(signature, _leastPixels);
  return signature;
}

PhAABB PhFurComponent3d::worldBounds() const {
  return _castShadows ? _bounds : PhAABB();
}

bool PhFurComponent3d::takeMotion3d(PhGpuCommandBuffer &, double time,
                                    double previousTime) {
  return _fur.hasMoved(time, previousTime);
}

void PhFurComponent3d::renderMotion3d(PhGpuCommandBuffer &commandBuffer,
                                      const PhMotionView &view) {
  _fur.drawMotion(commandBuffer, viewOf(view.viewProjection, view.height),
                  view);
}

PH_REGISTRATION {
  using C = PhFurComponent3d;
  using Groom = C::Groom;
  using Style = C::Style;
  using Swing = C::Swing;
  using Look = C::Look;
  PhType<C>("FurComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::Label, "Fur")
      .typeMeta(PhMeta::Description,
                "Fur, hair or grass on the mesh of its node, which swings as "
                "that moves and is blown about by Particle Forces.")
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Description, "How the fur is doing.")
      .property(
          "strands", [](const C &c) { return c.groom().count; },
          [](C &c, int value) {
            c.change(&Groom::count,
                     std::clamp(uint32_t(std::max(value, 1)), 1u,
                                PhFurRoots::MostStrands),
                     "strands");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 2000000)
      .meta(PhMeta::Step, 1000)
      .meta(PhMeta::Description, "How many there are on all of the mesh.")
      .property(
          "length", [](const C &c) { return c.style().length; },
          [](C &c, float value) {
            c.change(&Style::length, std::max(value, 1e-4f), "length");
          })
      .meta(PhMeta::Min, 0.0001)
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How long they are, in metres of the world.")
      .property(
          "lengthSpread", [](const C &c) { return c.style().lengthSpread; },
          [](C &c, float value) {
            c.change(&Style::lengthSpread, std::clamp(value, 0.0f, 1.0f),
                     "lengthSpread");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much shorter some of them are: 0 leaves all the same.")
      .property("lengthMap", &C::lengthMap, &C::setLengthMap)
      .meta(PhMeta::Description,
            "A picture by the mesh's texture coordinates: the darker its red, "
            "the shorter, and where it is black none grow.")
      .property("width", &C::width, &C::setWidth)
      .meta(PhMeta::Min, 1e-06)
      .meta(PhMeta::Step, 0.0001)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How wide one is at the skin. A hair is about "
                                 "0.00007, a blade of grass 0.004.")
      .property("tipWidth", &C::tipWidth, &C::setTipWidth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How wide its tip is, of that: 0 ends in a point.")
      .property(
          "points", [](const C &c) { return c.style().points; },
          [](C &c, int value) {
            c.change(&Style::points,
                     uint32_t(std::clamp(value, int(PhFur::LeastPoints),
                                         int(PhFur::MostPoints))),
                     "points");
          })
      .meta(PhMeta::Min, int(PhFur::LeastPoints))
      .meta(PhMeta::Max, int(PhFur::MostPoints))
      .meta(PhMeta::Description, "How many points each is drawn with: more for "
                                 "what is long or curled.")
      .property(
          "materialSlot", [](const C &c) { return c.groom().materialSlot; },
          [](C &c, int value) {
            c.change(&Groom::materialSlot, std::max(value, -1), "materialSlot");
          })
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Description,
            "Grows only where the mesh has this material slot; -1 is all over.")
      .property(
          "seed", [](const C &c) { return c.groom().seed; },
          [](C &c, int value) {
            c.change(&Groom::seed, uint32_t(std::max(value, 0)), "seed");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "Another number is another fur.")
      .property(
          "comb", [](const C &c) { return c.groom().comb; },
          [](C &c, const PhVector3f &value) {
            c.change(&Groom::comb, value, "comb");
          })
      .meta(PhMeta::Description, "The way it lies, as the mesh has its axes.")
      .property(
          "combSpread", [](const C &c) { return c.groom().combSpread; },
          [](C &c, float value) {
            c.change(&Groom::combSpread, std::clamp(value, 0.0f, 180.0f),
                     "combSpread");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Step, 5)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "How far off that way some lie.")
      .property(
          "lean", [](const C &c) { return c.groom().lean; },
          [](C &c, float value) {
            c.change(&Groom::lean, std::clamp(value, 0.0f, 1.0f), "lean");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "0 stands up, 1 lies on the skin.")
      .property(
          "bend", [](const C &c) { return c.groom().bend; },
          [](C &c, float value) {
            c.change(&Groom::bend, std::clamp(value, -1.0f, 1.0f), "bend");
          })
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much further down the tip is than the rest.")
      .property(
          "hang", [](const C &c) { return c.groom().hang; },
          [](C &c, float value) {
            c.change(&Groom::hang, std::clamp(value, 0.0f, 1.0f), "hang");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How soon it hangs down the way of the comb, over the body: 0 is "
            "fur or grass, more is long hair.")
      .property("guides", &C::guides, &C::setGuides)
      .meta(PhMeta::Description,
            "A node that shows lines, as a Geometry Graph makes them: each "
            "strand is as those near it, in place of the comb, and as long as "
            "they are.")
      .property(
          "guideReach", [](const C &c) { return c.groom().reach; },
          [](C &c, float value) {
            c.change(&Groom::reach, std::max(value, 0.0f), "guideReach");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Grows only so near to the lines of Guides; 0 is everywhere.")
      .property(
          "lengthScale", [](const C &c) { return c.style().lengthScale; },
          [](C &c, float value) {
            c.change(&Style::lengthScale, std::max(value, 0.0f), "lengthScale");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "Times how long the lines of Guides are.")
      .property(
          "clump", [](const C &c) { return c.style().clump; },
          [](C &c, float value) {
            c.change(&Style::clump, std::clamp(value, 0.0f, 1.0f), "clump");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How near together those of a clump are at the tip.")
      .property(
          "clumpSize", [](const C &c) { return c.groom().clumpSize; },
          [](C &c, float value) {
            c.change(&Groom::clumpSize, std::max(value, 0.0f), "clumpSize");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How far apart clumps are. 0 is none.")
      .property(
          "clumpShape", [](const C &c) { return c.style().clumpShape; },
          [](C &c, float value) {
            c.change(&Style::clumpShape, std::clamp(value, 0.05f, 10.0f),
                     "clumpShape");
          })
      .meta(PhMeta::Min, 0.05)
      .meta(PhMeta::Max, 10)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "Small, and they come together soon; large, only at the tip.")
      .property(
          "curl", [](const C &c) { return c.style().curl; },
          [](C &c, float value) {
            c.change(&Style::curl, std::max(value, 0.0f), "curl");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How wide its curls are.")
      .property(
          "curlTurns", [](const C &c) { return c.style().curlTurns; },
          [](C &c, float value) {
            c.change(&Style::curlTurns, std::clamp(value, 0.0f, 100.0f),
                     "curlTurns");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 100)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Description, "How many of them one has.")
      .property(
          "curlSpread", [](const C &c) { return c.style().curlSpread; },
          [](C &c, float value) {
            c.change(&Style::curlSpread, std::clamp(value, 0.0f, 1.0f),
                     "curlSpread");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "0 has those of a clump curl as one, 1 each by itself.")
      .property(
          "frizz", [](const C &c) { return c.style().frizz; },
          [](C &c, float value) {
            c.change(&Style::frizz, std::max(value, 0.0f), "frizz");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.0005)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How far off its way each goes by itself.")
      .property(
          "rootColor", [](const C &c) { return c.look().rootColor; },
          [](C &c, const PhColor &value) {
            c.change(&Look::rootColor, value, "rootColor");
          })
      .meta(PhMeta::Description, "Its colour at the skin.")
      .property(
          "tipColor", [](const C &c) { return c.look().tipColor; },
          [](C &c, const PhColor &value) {
            c.change(&Look::tipColor, value, "tipColor");
          })
      .meta(PhMeta::Description, "Its colour at the tip.")
      .property(
          "tipStart", [](const C &c) { return c.look().tipStart; },
          [](C &c, float value) {
            c.change(&Look::tipStart, std::clamp(value, 0.0f, 1.0f),
                     "tipStart");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How far up the colour of the tip begins to show.")
      .property("colorMap", &C::colorMap, &C::setColorMap)
      .meta(PhMeta::Description, "A picture by the mesh's texture coordinates "
                                 "that both colours are multiplied by.")
      .property(
          "colorSpread", [](const C &c) { return c.style().colorSpread; },
          [](C &c, float value) {
            c.change(&Style::colorSpread, std::clamp(value, 0.0f, 1.0f),
                     "colorSpread");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "How much lighter or darker each may be.")
      .property(
          "roughness", [](const C &c) { return c.look().roughness; },
          [](C &c, float value) {
            c.change(&Look::roughness, std::clamp(value, 0.0f, 1.0f),
                     "roughness");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "How wide its shine is along it.")
      .property(
          "roughnessAround",
          [](const C &c) { return c.look().roughnessAround; },
          [](C &c, float value) {
            c.change(&Look::roughnessAround, std::clamp(value, 0.0f, 1.0f),
                     "roughnessAround");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "And around it: more has the light go through it more evenly.")
      .property(
          "ior", [](const C &c) { return c.look().ior; },
          [](C &c, float value) {
            c.change(&Look::ior, std::clamp(value, 1.0f, 3.0f), "ior");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 3)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How much it bends light: hair has 1.55.")
      .property(
          "cuticleAngle", [](const C &c) { return c.look().cuticleAngle; },
          [](C &c, float value) {
            c.change(&Look::cuticleAngle, std::clamp(value, -20.0f, 20.0f),
                     "cuticleAngle");
          })
      .meta(PhMeta::Min, -20)
      .meta(PhMeta::Max, 20)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "How far the scales of its surface stand off it, which moves the "
            "shine along it: 2 to 4 on a hair, 0 for none.")
      .property(
          "sheen", [](const C &c) { return c.look().sheen; },
          [](C &c, const PhColor &value) {
            c.change(&Look::sheen, value, "sheen");
          })
      .meta(PhMeta::Description, "The tint of its shine.")
      .property(
          "scatter", [](const C &c) { return c.look().scatter; },
          [](C &c, float value) {
            c.change(&Look::scatter, std::clamp(value, 0.0f, 1.0f), "scatter");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much light goes on from strand to strand: more has it softer "
            "and brighter within.")
      .property("leastPixels", &C::leastPixels, &C::setLeastPixels)
      .meta(PhMeta::Min, 0.1)
      .meta(PhMeta::Max, 10)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Description,
            "Strands thinner than this in the picture are drawn so wide, and "
            "as many fewer of them: less is finer and slower.")
      .property("castShadows", &C::castShadows, &C::setCastShadows)
      .meta(PhMeta::Description, "Whether it casts shadows on other things.")
      .property(
          "swings", [](const C &c) { return c.swing().isOn; },
          [](C &c, bool value) { c.change(&Swing::isOn, value, "swings"); })
      .meta(PhMeta::Description, "Whether it moves while the scene plays.")
      .property(
          "stiffness", [](const C &c) { return c.swing().stiffness; },
          [](C &c, float value) {
            c.change(&Swing::stiffness, std::max(value, 0.0f), "stiffness");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Description, "How hard it keeps its shape near the skin: "
                                 "how often it would swing in a second.")
      .property(
          "tipStiffness", [](const C &c) { return c.swing().tipStiffness; },
          [](C &c, float value) {
            c.change(&Swing::tipStiffness, std::max(value, 0.0f),
                     "tipStiffness");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Description, "And at its tip.")
      .property(
          "damping", [](const C &c) { return c.swing().damping; },
          [](C &c, float value) {
            c.change(&Swing::damping, std::max(value, 0.0f), "damping");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Description, "How fast its swinging dies down.")
      .property("gravityScale", &C::gravityScale, &C::setGravityScale)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How much it hangs another way when it is turned over. How it is "
            "combed is how it hangs at the start.")
      .property(
          "guideCount", [](const C &c) { return c.groom().guides; },
          [](C &c, int value) {
            c.change(&Groom::guides,
                     std::clamp(uint32_t(std::max(value, 1)), 1u,
                                PhFurRoots::MostGuides),
                     "guideCount");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 20000)
      .meta(PhMeta::Step, 100)
      .meta(PhMeta::Description, "How many of them are worked out as they "
                                 "swing; the others go as these do.")
      .property("forceMask", &C::forceMask, &C::setForceMask)
      .meta(PhMeta::Description, "Which of the scene's Particle Forces blow it "
                                 "about, a bit for each group; 0 for none.")
      .property("collisionMask", &C::collisionMask, &C::setCollisionMask)
      .meta(PhMeta::Description,
            "Which layers' colliders press it down, a bit each; 0 for none.")
      .property(
          "thickness", [](const C &c) { return c.swing().thickness; },
          [](C &c, float value) {
            c.change(&Swing::thickness, std::max(value, 0.0f), "thickness");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How far it stays from what touches it.");
}
