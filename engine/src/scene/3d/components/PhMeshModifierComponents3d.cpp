#include "scene/3d/components/PhMeshModifierComponents3d.hpp"

#include "core/PhImage.hpp"
#include "core/PhMeshModify.hpp"
#include "core/PhMeshSimplify.hpp"
#include "math/PhNoise.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhMorphTargetsComponent3d.hpp"
#include "scene/3d/components/PhSkinComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>
#include <utility>

namespace {

constexpr float kRadians = std::numbers::pi_v<float> / 180.0f;

std::vector<PhMeshModifierComponent3d *> modifiersOf(const PhNode3d &node) {
  auto all = node.getComponents<PhMeshModifierComponent3d>();
  std::erase_if(all, [](const auto *each) { return !each->isEnabled(); });
  return all;
}

size_t trianglesOf(const PhMesh3d &mesh) {
  return (mesh.indexCount() ? mesh.indexCount() : mesh.vertexCount()) / 3;
}

PhDiagnostic counted(const PhMesh3d &mesh) {
  return PhDiagnostic::ok(std::format("{} triangles.", trianglesOf(mesh)));
}
PhDiagnostic noLines() {
  return PhDiagnostic::warning(
      "The mesh is lines, which have no surface to do this to.");
}

} // namespace

// ── In a row ─────────────────────────────────────────────────────────────────

PhMeshModifierComponent3d::PhMeshModifierComponent3d() {
  _status.setOwner(this);
}
PhMeshModifierComponent3d::~PhMeshModifierComponent3d() = default;

PhMesh3dResource *PhMeshModifierComponent3d::resultOn(const PhNode3d &node) {
  // Asked of every mesh in every draw, and few have any.
  if (!node.getComponent<PhMeshModifierComponent3d>())
    return nullptr;
  const auto all = modifiersOf(node);
  return all.empty() ? nullptr : all.back()->_drawn.get();
}

PhMeshModifierComponent3d::Mesh
PhMeshModifierComponent3d::meshNow(const PhNode3d &node) {
  const auto *component = node.getComponent<PhMeshComponent3d>();
  if (!component || !component->isEnabled())
    return nullptr;
  if (const auto all = modifiersOf(node); !all.empty())
    all.back()->lateUpdateContent();
  const PhMesh3dResource *made = resultOn(node);
  if (!made)
    made = component->unmodifiedMesh();
  return made ? made->mesh() : nullptr;
}

bool PhMeshModifierComponent3d::hasPieces(const PhNode3d &node) {
  return std::ranges::any_of(
      modifiersOf(node), [](const auto *each) { return each->takesApart(); });
}

std::shared_ptr<const PhMeshModifierComponent3d::Pieces>
PhMeshModifierComponent3d::piecesOn(const PhNode3d &node) {
  const auto all = modifiersOf(node);
  const auto last =
      std::ranges::find_if(all.rbegin(), all.rend(),
                           [](const auto *each) { return each->takesApart(); });
  if (last == all.rend() || !meshNow(node))
    return nullptr;
  return (*last)->pieces();
}

void PhMeshModifierComponent3d::lateUpdateContent() {
  PhNode3d *owner = node();
  auto *component = owner ? owner->getComponent<PhMeshComponent3d>() : nullptr;
  if (!component) {
    _drawn.reset();
    return report(
        PhDiagnostic::error("No mesh to change: add a Mesh beside it."));
  }
  // The last of them does it for all.
  const auto all = modifiersOf(*owner);
  if (all.empty() || all.back() != this) {
    _drawn.reset();
    return;
  }
  // Where the joints are now, whichever of the two is listed first.
  if (auto *skin = owner->getComponent<PhSkinComponent3d>();
      skin && skin->isEnabled())
    skin->deform();
  else if (auto *morphs = owner->getComponent<PhMorphTargetsComponent3d>();
           morphs && morphs->isEnabled())
    morphs->morph();
  const PhMesh3dResource *plain = component->unmodifiedMesh();
  Mesh mesh = plain ? plain->mesh() : nullptr;
  if (mesh && !mesh->isValid())
    mesh.reset();
  const bool hadMesh = mesh != nullptr;

  // How much of what is done now each point gets; null for all of it.
  Weights weights;
  std::vector<PhMeshModifierComponent3d *> weighing;
  for (PhMeshModifierComponent3d *each : all) {
    const bool changed = each->lookAround();
    if (each->needsMesh() && !mesh) {
      each->_source.reset();
      each->_made.reset();
      each->_current = false;
      each->report(PhDiagnostic::info(
          hadMesh ? "The one before it leaves nothing to do this to."
                  : "The Mesh beside it has none chosen."));
      continue;
    }
    if (each->weighs()) {
      if (!each->_current || changed)
        each->_weighed.clear();
      each->_current = true;
      weights = each->weightsOn(mesh, weights);
      weighing.push_back(each);
      continue;
    }
    if (!each->_current || changed || each->_weights != weights ||
        (each->takesMesh() && each->_source != mesh)) {
      each->_source = each->takesMesh() ? mesh : nullptr;
      each->_weights = weights;
      each->_made = each->modify(mesh);
      each->_current = true;
      if (weights && each->_source && !each->heedsWeights())
        if (Mesh part = PhMeshModify::partWay(mesh, each->_made, *weights))
          each->_made = std::move(part);
      each->_points = weights && each->_made && each->_made->isValid()
                          ? PhMeshModify::verticesOf(*each->_made).size()
                          : 0;
    }
    mesh = each->_made;
    if (mesh && !mesh->isValid())
      mesh.reset();
    // Other triangles have other points, which are weighed anew.
    if (weights && mesh && each->_points != weights->size()) {
      weights.reset();
      for (auto *one : weighing)
        weights = one->weightsOn(mesh, weights);
    }
  }
  // Those of meshes that are no more go.
  for (auto *each : weighing) {
    std::erase_if(each->_weighed,
                  [](const Weighed &one) { return !one.isUsed; });
    for (Weighed &one : each->_weighed)
      one.isUsed = false;
  }
  if (!mesh) {
    // Nothing is what it came to, and not the mesh there was.
    if (!hadMesh && std::ranges::all_of(
                        all, [](auto *each) { return each->needsMesh(); })) {
      _drawn.reset();
      return;
    }
    mesh = std::make_shared<PhMesh3d>();
    if (_drawn && !_drawn->mesh()->isValid())
      return;
  }
  if (!_drawn)
    _drawn = std::make_shared<PhMesh3dResource>();
  else if (_drawn->mesh() == mesh)
    return;
  _drawn->setMesh(mesh);
  // Uploaded here, outside any render pass, rather than at the first draw.
  if (mesh->isValid())
    _drawn->prepareGpuResources();
}

PhMeshModifierComponent3d::Weights
PhMeshModifierComponent3d::weightsOn(const Mesh &mesh, const Weights &before) {
  for (Weighed &each : _weighed)
    if (each.mesh == mesh && each.before == before) {
      each.isUsed = true;
      return each.weights;
    }
  auto weights =
      std::make_shared<const std::vector<float>>(weigh(*mesh, before.get()));
  _weighed.push_back({mesh, before, weights, true});
  return weights;
}

bool PhMeshModifierComponent3d::hasMaterial(uint32_t slot) const {
  const auto *renderer =
      node() ? node()->getComponent<PhMeshRendererComponent3d>() : nullptr;
  return renderer &&
         (renderer->getLiveMaterialAt(slot) || renderer->getMaterialAt(slot));
}

void PhMeshModifierComponent3d::onUnload() {
  _drawn.reset();
  _source.reset();
  _made.reset();
  _weights.reset();
  _weighed.clear();
  _current = false;
  PhComponent3d::onUnload();
}

// ── Subdivide ────────────────────────────────────────────────────────────────

void PhMeshSubdivideComponent3d::setLevels(int levels) {
  change(_levels, std::clamp(levels, 0, 7), "levels");
}
void PhMeshSubdivideComponent3d::setCrease(float degrees) {
  change(_crease, std::clamp(degrees, 0.0f, 180.0f), "crease");
}
PhMeshModifierComponent3d::Mesh
PhMeshSubdivideComponent3d::modify(const Mesh &mesh) {
  if (mesh->topology() == PhMesh3d::Topology::Lines) {
    report(noLines());
    return mesh;
  }
  int reached = 0;
  const Mesh made = PhMeshModify::subdivide(mesh, _levels, _round, _crease,
                                            2'000'000, &reached);
  report(reached < _levels
             ? PhDiagnostic::warning(std::format(
                   "Done {} times of {}: once more would be over two million "
                   "triangles.",
                   reached, _levels))
             : counted(*made));
  return made;
}

// ── Decimate ─────────────────────────────────────────────────────────────────

void PhMeshDecimateComponent3d::setKeep(float share) {
  change(_keep, std::clamp(share, 0.0f, 1.0f), "keep");
}
void PhMeshDecimateComponent3d::setError(float metres) {
  change(_error, std::max(metres, 0.0f), "error");
}
void PhMeshDecimateComponent3d::setCrease(float degrees) {
  change(_crease, std::clamp(degrees, 0.0f, 180.0f), "crease");
}
PhMeshModifierComponent3d::Mesh
PhMeshDecimateComponent3d::modify(const Mesh &mesh) {
  if (mesh->topology() == PhMesh3d::Topology::Lines) {
    report(noLines());
    return mesh;
  }
  const PhAABB &bounds = mesh->localBounds();
  // Without a limit, as far as the mesh is large.
  const float error =
      _error > 0.0f ? _error : (bounds.max - bounds.min).length();
  const Mesh made =
      _keep >= 1.0f ? mesh : phSimplifyRenderMesh(mesh, error, _crease, _keep);
  report(PhDiagnostic::ok(std::format("{} triangles of {}.", trianglesOf(*made),
                                      trianglesOf(*mesh))));
  return made;
}

// ── Smooth ───────────────────────────────────────────────────────────────────

void PhMeshSmoothComponent3d::setTimes(int times) {
  change(_times, std::clamp(times, 0, 200), "times");
}
void PhMeshSmoothComponent3d::setStrength(float strength) {
  change(_strength, std::clamp(strength, 0.0f, 1.0f), "strength");
}
PhMeshModifierComponent3d::Mesh
PhMeshSmoothComponent3d::modify(const Mesh &mesh) {
  if (mesh->topology() == PhMesh3d::Topology::Lines) {
    report(noLines());
    return mesh;
  }
  const Mesh made = PhMeshModify::smooth(mesh, _times, _strength, _keepsVolume);
  report(counted(*made));
  return made;
}

// ── Normals ──────────────────────────────────────────────────────────────────

void PhMeshNormalsComponent3d::setCrease(float degrees) {
  change(_crease, std::clamp(degrees, 0.0f, 180.0f), "crease");
}
PhMeshModifierComponent3d::Mesh
PhMeshNormalsComponent3d::modify(const Mesh &mesh) {
  if (mesh->topology() == PhMesh3d::Topology::Lines) {
    report(noLines());
    return mesh;
  }
  PhMeshModify::Shading shading;
  const Mesh made = PhMeshModify::shade(
      mesh, _crease, static_cast<PhMeshModify::Facing>(_facing), &shading);
  if (shading.torn > 0 && _facing == PhMeshFacing::Keep)
    report(PhDiagnostic::warning(
        "Some of its triangles face the other way than those beside them. "
        "Facing Outward turns them."));
  else
    report(PhDiagnostic::ok(
        shading.turned > 0
            ? std::format("{} hard edges; {} of {} triangles turned.",
                          shading.hard, shading.turned, trianglesOf(*made))
            : std::format("{} hard edges.", shading.hard)));
  return made;
}

// ── Twist, bend, taper ───────────────────────────────────────────────────────

void PhMeshDeformComponent3d::setKind(PhMeshDeformKind kind) {
  if (_kind == kind)
    return;
  change(_kind, kind, "kind");
  notifyPropertyChanged("turns");
}
void PhMeshDeformComponent3d::setFrom(float share) {
  change(_from, std::clamp(share, 0.0f, 1.0f), "from");
}
void PhMeshDeformComponent3d::setTo(float share) {
  change(_to, std::clamp(share, 0.0f, 1.0f), "to");
}

PhMeshModifierComponent3d::Mesh
PhMeshDeformComponent3d::modify(const Mesh &mesh) {
  const int along = static_cast<int>(_axis);
  // The other two, so that a turn about the axis is the same way for each.
  const int side = (along + 1) % 3, other = (along + 2) % 3;
  const PhAABB &bounds = mesh->localBounds();
  const float low = bounds.min[along];
  const float height = bounds.max[along] - low;
  if (height <= 0.0f) {
    report(PhDiagnostic::info(
        "The mesh is flat along that axis: there is nothing to do."));
    return mesh;
  }
  const float start = low + height * std::min(_from, _to);
  const float length = std::max(height * std::abs(_to - _from), 1e-6f);
  const float angle = _angle * kRadians;

  Mesh made;
  switch (_kind) {
  case PhMeshDeformKind::Twist:
    made = PhMeshModify::move(mesh, [&](const PhVector3f &at) {
      const float turn =
          angle * std::clamp((at[along] - start) / length, 0.0f, 1.0f);
      const float c = std::cos(turn), s = std::sin(turn);
      PhVector3f out = at;
      out[side] = at[side] * c - at[other] * s;
      out[other] = at[side] * s + at[other] * c;
      return out;
    });
    break;
  case PhMeshDeformKind::Taper:
    made = PhMeshModify::move(mesh, [&](const PhVector3f &at) {
      const float width = std::lerp(
          1.0f, _width, std::clamp((at[along] - start) / length, 0.0f, 1.0f));
      PhVector3f out = at;
      out[side] *= width;
      out[other] *= width;
      return out;
    });
    break;
  case PhMeshDeformKind::Bend: {
    if (std::abs(angle) < 1e-5f) {
      made = mesh;
      break;
    }
    // The axis goes round a circle this large, straight before and after.
    const float circle = length / angle;
    const float c = std::cos(_direction * kRadians),
                s = std::sin(_direction * kRadians);
    made = PhMeshModify::move(mesh, [&](const PhVector3f &at) {
      const float towards = at[side] * c + at[other] * s;
      const float across = at[other] * c - at[side] * s;
      const float up = at[along] - start;
      const float within = std::clamp(up, 0.0f, length);
      const float turn = within / circle;
      const float rest = up - within;
      const float from = circle - towards;
      const float bent = circle - from * std::cos(turn) + rest * std::sin(turn);
      PhVector3f out;
      out[along] = start + from * std::sin(turn) + rest * std::cos(turn);
      out[side] = bent * c - across * s;
      out[other] = bent * s + across * c;
      return out;
    });
    break;
  }
  }
  report(PhDiagnostic::ok("Done."));
  return made;
}

// ── Displace ─────────────────────────────────────────────────────────────────

PhMeshDisplaceComponent3d::PhMeshDisplaceComponent3d() = default;
PhMeshDisplaceComponent3d::~PhMeshDisplaceComponent3d() = default;

void PhMeshDisplaceComponent3d::setSize(float metres) {
  change(_size, std::max(metres, 0.001f), "size");
}
void PhMeshDisplaceComponent3d::setDetail(int layers) {
  change(_detail, std::clamp(layers, 1, 8), "detail");
}
PhRef<PhTextureResource> PhMeshDisplaceComponent3d::picture() const {
  return _picture;
}
void PhMeshDisplaceComponent3d::setPicture(PhRef<PhTextureResource> picture) {
  if (_picture.get() == picture.get())
    return;
  _picture = std::move(picture);
  _image.reset();
  // Looked at in the next step, which finds another image.
  notifyPropertyChanged("picture");
}

bool PhMeshDisplaceComponent3d::hasLiveContent() const {
  if (_amount == 0.0f)
    return false;
  if (_source == PhMeshDisplaceSource::Noise)
    return _speed != 0.0f;
  return _picture && _picture->isLive();
}

bool PhMeshDisplaceComponent3d::lookAround() {
  if (_source == PhMeshDisplaceSource::Noise) {
    const PhScene *scene = node() ? node()->scene() : nullptr;
    const double time = scene && _speed != 0.0f ? scene->contentTime() : 0.0;
    return std::exchange(_time, time) != time && _amount != 0.0f;
  }
  auto image = _picture ? _picture->acquireImage() : nullptr;
  const bool another = image != _image;
  _image = std::move(image);
  return another;
}

PhMeshModifierComponent3d::Mesh
PhMeshDisplaceComponent3d::modify(const Mesh &mesh) {
  if (mesh->topology() == PhMesh3d::Topology::Lines) {
    report(noLines());
    return mesh;
  }
  if (_source == PhMeshDisplaceSource::Picture) {
    if (!_picture) {
      report(PhDiagnostic::info("Choose the picture."));
      return mesh;
    }
    if (!_image || !_image->isValid()) {
      report(PhDiagnostic::warning(
          "The picture is not there to be read: it is still being loaded, or "
          "is only on the graphics card."));
      return mesh;
    }
  }
  if (_amount == 0.0f) {
    report(PhDiagnostic::info("The amount is 0."));
    return mesh;
  }
  report(PhDiagnostic::ok("Done."));
  if (_source == PhMeshDisplaceSource::Noise) {
    const double moment = _time * _speed;
    const auto seed = static_cast<uint64_t>(_seed);
    return PhMeshModify::displace(mesh, [&](const PhMesh3d::Vertex &vertex) {
      double sum = 0.0, share = 1.0, whole = 0.0, scale = 1.0 / _size;
      for (int i = 0; i < _detail; ++i) {
        sum += share * PhNoise::smooth(vertex.position.x() * scale,
                                       vertex.position.y() * scale,
                                       vertex.position.z() * scale, moment,
                                       seed + i);
        whole += share;
        share *= 0.5;
        scale *= 2.0;
      }
      return static_cast<float>(sum / whole) * _amount;
    });
  }
  return PhMeshModify::displace(mesh, [&](const PhMesh3d::Vertex &vertex) {
    return (PhMeshModify::brightness(*_image, vertex.texCoord) - _middle) *
           _amount;
  });
}

// ── Metaballs ────────────────────────────────────────────────────────────────

void PhMetaballsComponent3d::setRadius(float metres) {
  change(_radius, std::max(metres, 0.0f), "radius");
}
void PhMetaballsComponent3d::setReach(float radii) {
  change(_reach, std::clamp(radii, 0.02f, 10.0f), "reach");
}
void PhMetaballsComponent3d::setCell(float metres) {
  change(_cell, std::max(metres, 0.001f), "cell");
}

bool PhMetaballsComponent3d::lookAround() {
  std::vector<PhMatrix4f> balls;
  for (size_t i = 0; node() && i < node()->childCount(); ++i)
    if (PhNode3d *child = node()->getChild(i);
        child && child->isActiveInHierarchy())
      balls.push_back(child->transform().toMatrix());
  if (balls == _balls)
    return false;
  _balls = std::move(balls);
  return true;
}

PhMeshModifierComponent3d::Mesh PhMetaballsComponent3d::modify(const Mesh &) {
  if (_balls.empty()) {
    report(PhDiagnostic::info(
        "Add a node under this one for each ball, and move and scale it."));
    return nullptr;
  }
  std::vector<PhMeshModify::Ball> balls;
  for (const PhMatrix4f &place : _balls) {
    Eigen::Matrix4f scaled = place.toEigen();
    scaled.leftCols<3>() *= _radius;
    balls.push_back({PhMatrix4f(scaled)});
  }
  float used = _cell;
  const Mesh made = PhMeshModify::metaballs(balls, _reach, _cell, 160, &used);
  if (used > _cell * 1.001f)
    report(PhDiagnostic::warning(std::format(
        "Drawn at {:.3f} m, which is as fine as balls this far apart can be.",
        used)));
  else
    report(PhDiagnostic::ok(std::format("{} balls, {} triangles.", balls.size(),
                                        trianglesOf(*made))));
  return made;
}

PH_REGISTRATION {
  PhType<PhMeshModifierComponent3d>("MeshModifierComponent3d")
      .module("Scene3d")
      .base<PhComponent3d>()
      .readOnlyProperty("status", &PhMeshModifierComponent3d::status)
      .meta(PhMeta::Transient);

  using Subdivide = PhMeshSubdivideComponent3d;
  PhType<Subdivide>("MeshSubdivideComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Subdivide")
      .property("levels", &Subdivide::levels, &Subdivide::setLevels)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 7)
      .meta(PhMeta::Description,
            "How often each triangle becomes four: 3 is 64 times as many.")
      .property("round", &Subdivide::round, &Subdivide::setRound)
      .meta(PhMeta::Description,
            "Draws the surface smooth between its points, edges included: a "
            "cube comes near a ball. Off, it keeps its shape and only has more "
            "points, for Displace or Deform to move.")
      .property("crease", &Subdivide::crease, &Subdivide::setCrease)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::EditorVisibleWhen, "round")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description,
            "An edge that bends more than this stays one. 180 rounds all of "
            "them.");

  using Decimate = PhMeshDecimateComponent3d;
  PhType<Decimate>("MeshDecimateComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Decimate")
      .property("keep", &Decimate::keep, &Decimate::setKeep)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "The share of its triangles that stays. More do where the shape "
            "would be lost.")
      .property("error", &Decimate::error, &Decimate::setError)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "No part of the surface moves further than this, however many "
            "triangles that leaves. 0 is no limit.")
      .property("crease", &Decimate::crease, &Decimate::setCrease)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "An edge that bends more than this is drawn as one; the rest is "
            "shaded smooth.");

  using Smooth = PhMeshSmoothComponent3d;
  PhType<Smooth>("MeshSmoothComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Smooth")
      .property("times", &Smooth::times, &Smooth::setTimes)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 200)
      .meta(PhMeta::Description,
            "How often each point moves towards the middle of its neighbours.")
      .property("strength", &Smooth::strength, &Smooth::setStrength)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How far each time.")
      .property("keepVolume", &Smooth::keepsVolume, &Smooth::setKeepsVolume)
      .meta(PhMeta::Description,
            "Only what is small goes. Off, all of it shrinks as well.");

  PhEnum<PhMeshFacing>("MeshFacing")
      .module("Scene3d")
      .value("Keep", PhMeshFacing::Keep)
      .value("Outward", PhMeshFacing::Outward)
      .value("Inward", PhMeshFacing::Inward);
  using Normals = PhMeshNormalsComponent3d;
  PhType<Normals>("MeshNormalsComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Normals")
      .typeMeta(PhMeta::Description,
                "Shades the mesh anew from its triangles, for one that is "
                "dark, blotched or all facets where it should be round. Put "
                "it last, after what changes the shape.")
      .property("crease", &Normals::crease, &Normals::setCrease)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "An edge that bends more than this is drawn as one; the rest is "
            "shaded smooth. 0 shows every face flat, 180 none.")
      .property("facing", &Normals::facing, &Normals::setFacing)
      .meta(PhMeta::Description,
            "Keep leaves the triangles as they are. Outward turns those that "
            "are inside out, each part of the mesh by itself. Inward is for a "
            "room or a dome that is looked at from within.");

  PhEnum<PhMeshDeformKind>("MeshDeformKind")
      .module("Scene3d")
      .value("Twist", PhMeshDeformKind::Twist)
      .value("Bend", PhMeshDeformKind::Bend)
      .value("Taper", PhMeshDeformKind::Taper);
  PhEnum<PhMeshDeformAxis>("MeshDeformAxis")
      .module("Scene3d")
      .value("X", PhMeshDeformAxis::X)
      .value("Y", PhMeshDeformAxis::Y)
      .value("Z", PhMeshDeformAxis::Z);
  using Deform = PhMeshDeformComponent3d;
  PhType<Deform>("MeshDeformComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Twist, Bend, Taper")
      .property("kind", &Deform::kind, &Deform::setKind)
      .meta(PhMeta::Description,
            "Turned along the axis, bent into an arc, or thinner or wider "
            "towards its end. It takes points to bend at: Subdivide first "
            "where there are few.")
      .property("axis", &Deform::axis, &Deform::setAxis)
      .meta(PhMeta::Description, "Through the node, in its own directions.")
      .readOnlyProperty("turns", &Deform::turns)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("angle", &Deform::angle, &Deform::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::EditorVisibleWhen, "turns")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description,
            "How far one end is turned against the other. Bent by 360, it "
            "closes to a ring.")
      .property("direction", &Deform::direction, &Deform::setDirection)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, "Bend")
      .meta(PhMeta::Description, "Which way it bends, about the axis.")
      .property("width", &Deform::width, &Deform::setWidth)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, "Taper")
      .meta(PhMeta::Description,
            "How wide its far end is: 0 is a point, and 2 twice as wide.")
      .property("from", &Deform::from, &Deform::setFrom)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "Where along the mesh it begins: 0 at its low end, 1 at the high "
            "one. What is before stays as it is.")
      .property("to", &Deform::to, &Deform::setTo)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "Where it ends. What is after goes along, and no further.");

  PhEnum<PhMeshDisplaceSource>("MeshDisplaceSource")
      .module("Scene3d")
      .value("Noise", PhMeshDisplaceSource::Noise)
      .value("Picture", PhMeshDisplaceSource::Picture);
  using Displace = PhMeshDisplaceComponent3d;
  PhType<Displace>("MeshDisplaceComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Displace")
      .property("source", &Displace::source, &Displace::setSource)
      .meta(PhMeta::Description,
            "What says how far each point goes: noise, or how bright a picture "
            "is there.")
      .property("amount", &Displace::amount, &Displace::setAmount)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far at most, outwards; below 0, inwards. It moves the points "
            "there are: Subdivide first where there are few.")
      .property("size", &Displace::size, &Displace::setSize)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, "Noise")
      .meta(PhMeta::Description, "How large the bumps are.")
      .property("detail", &Displace::detail, &Displace::setDetail)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 8)
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, "Noise")
      .meta(PhMeta::Description,
            "Layers of it, each half as large and half as high.")
      .property("speed", &Displace::speed, &Displace::setSpeed)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "/s")
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, "Noise")
      .meta(PhMeta::Description,
            "How quickly it becomes another. 0 keeps still, and costs nothing "
            "once done.")
      .property("seed", &Displace::seed, &Displace::setSeed)
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, "Noise")
      .meta(PhMeta::Description, "Another number, another noise.")
      .property("picture", &Displace::picture, &Displace::setPicture)
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, "Picture")
      .meta(PhMeta::Description,
            "Laid on by the mesh's texture coordinates. One the processor can "
            "read: a file or a camera, and not one that is drawn.")
      .property("middle", &Displace::middle, &Displace::setMiddle)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, "Picture")
      .meta(PhMeta::Description,
            "How bright it is where the surface stays: brighter goes out and "
            "darker in.");

  using Metaballs = PhMetaballsComponent3d;
  PhType<Metaballs>("MetaballsComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Metaballs")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::CompanionComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Label, "Metaballs")
      .property("radius", &Metaballs::radius, &Metaballs::setRadius)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How large a ball of scale 1 is. There is one for each node right "
            "under this one; its scale makes it larger, or longer.")
      .property("reach", &Metaballs::reach, &Metaballs::setReach)
      .meta(PhMeta::Min, 0.02)
      .meta(PhMeta::Max, 10)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "From how far off they flow together, in radii.")
      .property("cell", &Metaballs::cell, &Metaballs::setCell)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How finely it is drawn. Half as large is about eight times the "
            "work.");
}
