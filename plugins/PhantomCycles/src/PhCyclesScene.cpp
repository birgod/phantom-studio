#include "PhCyclesScene.hpp"

#include "PhCyclesMaterials.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numbers>
#include <set>
#include <span>
#include <utility>
#include <vector>

#include <scene/background.h>
#include <scene/camera.h>
#include <scene/film.h>
#include <scene/hair.h>
#include <scene/image_vdb.h>
#include <scene/integrator.h>
#include <scene/light.h>
#include <scene/mesh.h>
#include <scene/object.h>
#include <scene/pass.h>
#include <scene/shader_graph.h>
#include <scene/shader_nodes.h>
#include <scene/volume.h>

namespace {
using ccl::float3;
using ccl::make_float3;
using Shot = PhSceneShot;
using Surface = PhSceneShot::Surface;

constexpr float kPi = std::numbers::pi_v<float>;

ccl::Transform toCycles(const PhMatrix4f &matrix) {
  return ccl::make_transform(matrix(0, 0), matrix(0, 1), matrix(0, 2),
                             matrix(0, 3), matrix(1, 0), matrix(1, 1),
                             matrix(1, 2), matrix(1, 3), matrix(2, 0),
                             matrix(2, 1), matrix(2, 2), matrix(2, 3));
}
// A frame by its three axes and its middle.
ccl::Transform frame(const float3 &x, const float3 &y, const float3 &z,
                     const float3 &at) {
  return ccl::make_transform(x.x, y.x, z.x, at.x, x.y, y.y, z.y, at.y, x.z, y.z,
                             z.z, at.z);
}

uint32_t visibleAs(bool isSeen, bool castsShadows) {
  uint32_t to = ccl::PATH_RAY_VISIBILITY_ALL;
  if (!isSeen)
    to &= ~uint32_t(ccl::PATH_RAY_VISIBILITY_CAMERA);
  if (!castsShadows)
    to &= ~uint32_t(ccl::PATH_RAY_VISIBILITY_SHADOW);
  return to;
}

void paint(ccl::Geometry &geometry, std::initializer_list<ccl::Node *> with) {
  ccl::array<ccl::Node *> used;
  for (ccl::Node *shader : with)
    used.push_back_slow(shader);
  geometry.set_used_shaders(used);
}

class Filling {
public:
  Filling(const Shot &shot, ccl::Scene &scene,
          std::map<std::string, int> &leftOut)
      : _shot(shot), _scene(scene), _leftOut(leftOut), _materials(shot, scene) {
  }

  void fill() {
    for (const Shot::Thing &thing : _shot.things)
      add(thing);
    for (const Shot::Strands &strands : _shot.strands)
      add(strands);
    for (const Shot::Smoke &smoke : _shot.smokes)
      add(smoke);
    for (const Shot::Light &light : _shot.lights)
      add(light);
    addSky();
    look();
  }

private:
  ccl::Object *put(ccl::Geometry *geometry, const ccl::Transform &at) {
    auto *object = _scene.create_node<ccl::Object>();
    object->set_geometry(geometry);
    object->set_tfm(at);
    return object;
  }

  // One that shines, which no eye sees but in what mirrors it.
  ccl::Object *putLamp(ccl::Geometry *geometry, const ccl::Transform &at) {
    ccl::Object *object = put(geometry, at);
    object->set_visibility(visibleAs(false, true));
    // What only catches shadows gets its light, too.
    object->set_is_shadow_catcher(true);
    return object;
  }

  void add(const Shot::Thing &thing);
  void addMesh(const Shot::Thing &thing);
  void add(const Shot::Strands &strands);
  void add(const Shot::Smoke &smoke);
  void add(const Shot::Light &light);
  void addSky();
  void look();
  // Along the picture of a map at each corner, of the surfaces that `liesIn`
  // has a placement for. `turned`: the mesh's own coordinates, and the
  // placement's rotation turns what comes of them in the surface.
  template <typename LiesIn>
  void addTangents(ccl::Mesh &mesh, const Shot::Thing &thing, const char *name,
                   const LiesIn &liesIn, bool turned = false);

  const Shot &_shot;
  ccl::Scene &_scene;
  std::map<std::string, int> &_leftOut;
  PhCyclesMaterials _materials;
};

// ── Meshes ───────────────────────────────────────────────────────────────────

// Each triangle with the slot it is in.
template <typename Each>
void eachTriangle(const PhMesh3d &mesh, const Each &each) {
  const std::span<const uint32_t> indices(
      reinterpret_cast<const uint32_t *>(mesh.indexData().data()),
      mesh.indexCount());
  const uint32_t vertices = mesh.vertexCount();
  const auto part = [&](uint32_t first, uint32_t count, int32_t offset,
                        uint32_t slot) {
    for (uint32_t i = first; i + 2 < first + count && i + 2 < indices.size();
         i += 3) {
      std::array<uint32_t, 3> corners;
      bool isThere = true;
      for (uint32_t k = 0; k < 3; ++k) {
        corners[k] =
            static_cast<uint32_t>(int64_t{indices[i + k]} + int64_t{offset});
        isThere = isThere && corners[k] < vertices;
      }
      if (isThere)
        each(corners, slot);
    }
  };
  if (mesh.subMeshes().empty())
    part(0, mesh.indexCount(), 0, 0);
  for (const auto &sub : mesh.subMeshes())
    part(sub.firstIndex, sub.indexCount, sub.vertexOffset,
         sub.materialSlotIndex);
}

// The face of water as all the water below it, for Cycles has only what is
// inside of something: sides and a ground are added, black where the face is
// white, `deep` below its lowest place.
std::shared_ptr<const PhMesh3d> filled(const PhMesh3d &face, float deep) {
  const auto from = face.vertices();
  const auto count = static_cast<uint32_t>(from.size());
  std::vector<PhMesh3d::Vertex> vertices(from.begin(), from.end());
  float lowest = 0.0f;
  for (auto &vertex : vertices) {
    vertex.color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
    lowest = std::min(lowest, vertex.position.y());
  }
  vertices.insert(vertices.end(), from.begin(), from.end());
  vertices.insert(vertices.end(), from.begin(), from.end());
  for (uint32_t i = count; i < 3 * count; ++i) {
    vertices[i].color = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
    if (i >= 2 * count)
      vertices[i].position[1] = lowest - deep;
  }
  std::vector<uint32_t> indices;
  std::set<std::pair<uint32_t, uint32_t>> edges;
  eachTriangle(face, [&](const std::array<uint32_t, 3> &corners, uint32_t) {
    for (size_t k = 0; k < 3; ++k) {
      indices.push_back(corners[k]);
      edges.emplace(corners[k], corners[(k + 1) % 3]);
    }
    for (size_t k = 3; k-- > 0;)
      indices.push_back(corners[k] + 2 * count);
  });
  for (const auto &[a, b] : edges)
    if (!edges.contains({b, a}))
      for (const uint32_t corner : {b + count, a + count, a + 2 * count,
                                    b + count, a + 2 * count, b + 2 * count})
        indices.push_back(corner);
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

template <typename LiesIn>
void Filling::addTangents(ccl::Mesh &mesh, const Shot::Thing &thing,
                          const char *name, const LiesIn &liesIn, bool turned) {
  const auto vertices = thing.mesh->vertices();
  const auto &second = thing.mesh->secondTexCoords();
  const ccl::string named = name;
  auto *along = mesh.attributes
                    .add(ccl::ustring(named + ".tangent"), ccl::TypeVector,
                         ccl::ATTR_ELEMENT_CORNER)
                    ->data_for_write<ccl::packed_float3>();
  float *sign = mesh.attributes
                    .add(ccl::ustring(named + ".tangent_sign"), ccl::TypeFloat,
                         ccl::ATTR_ELEMENT_CORNER)
                    ->data_for_write<float>();
  size_t at = 0;
  eachTriangle(*thing.mesh, [&](const std::array<uint32_t, 3> &corners,
                                uint32_t slot) {
    Eigen::Vector3f right(1.0f, 0.0f, 0.0f), up(0.0f, 1.0f, 0.0f);
    if (const PhUvPlacement *lies = liesIn(slot)) {
      const bool isSecond =
          lies->uvSet == 1 && second.size() == vertices.size();
      std::array<Eigen::Vector3f, 3> place;
      std::array<Eigen::Vector2f, 3> uv;
      for (size_t k = 0; k < 3; ++k) {
        place[k] = vertices[corners[k]].position.toEigen();
        const PhVector2f &own =
            isSecond ? second[corners[k]] : vertices[corners[k]].texCoord;
        uv[k] = (turned ? own : lies->at(own)).toEigen();
      }
      const Eigen::Vector3f x = place[1] - place[0], y = place[2] - place[0];
      const Eigen::Vector2f uvX = uv[1] - uv[0], uvY = uv[2] - uv[0];
      const float turn = uvX.x() * uvY.y() - uvX.y() * uvY.x() < 0 ? -1.f : 1.f;
      // The way its picture goes to the right, and the way it goes up.
      right = (x * uvY.y() - y * uvX.y()) * turn;
      up = (x * uvY.x() - y * uvX.x()) * turn;
      if (turned) {
        const float angle = lies->rotation * kPi / 180.0f;
        right = right.normalized() * std::cos(angle) +
                up.normalized() * std::sin(angle);
      }
    }
    for (const uint32_t corner : corners) {
      const Eigen::Vector3f normal = vertices[corner].normal.toEigen();
      Eigen::Vector3f flat = right - normal * normal.dot(right);
      if (!(flat.squaredNorm() > 0.0f))
        flat = normal.unitOrthogonal();
      flat.normalize();
      along[at] = make_float3(flat.x(), flat.y(), flat.z());
      sign[at] = normal.cross(flat).dot(up) < 0.0f ? -1.0f : 1.0f;
      ++at;
    }
  });
}

void Filling::add(const Shot::Thing &thing) {
  if (!thing.surfaces.empty() && !thing.places.empty() &&
      _shot.surfaces[size_t(thing.surfaces[0])].isWater) {
    const float tall =
        thing.places[0].toWorld.toEigen().col(1).head<3>().norm();
    Shot::Thing water = thing;
    // Of what goes furthest through it, less than a hundredth is left there.
    water.mesh = filled(
        *thing.mesh,
        10.0f * _shot.surfaces[size_t(thing.surfaces[0])].transmissionDepth /
            std::max(tall, 1e-6f));
    water.castsShadows = true; // else its dark ends nowhere for the light
    addMesh(water);
    return;
  }
  addMesh(thing);
}

void Filling::addMesh(const Shot::Thing &thing) {
  const PhMesh3d &from = *thing.mesh;
  const auto vertices = from.vertices();
  size_t triangles = 0;
  eachTriangle(from, [&](const auto &, uint32_t) { ++triangles; });
  if (triangles == 0 || thing.surfaces.empty() || thing.places.empty())
    return;

  const auto isWhite = [](const PhColor &color) {
    return color.r == 1.0f && color.g == 1.0f && color.b == 1.0f &&
           color.a == 1.0f;
  };
  const bool hasColors = std::ranges::any_of(
      vertices, [&](const auto &vertex) { return !isWhite(vertex.color); });
  const bool hasPlaceColors = std::ranges::any_of(
      thing.places, [&](const auto &place) { return !isWhite(place.color); });
  const auto slotOf = [&](uint32_t slot) {
    return std::min<size_t>(slot, thing.surfaces.size() - 1);
  };
  const auto surfaceIn = [&](uint32_t slot) -> const Surface & {
    return _shot.surfaces[size_t(thing.surfaces[slotOf(slot)])];
  };

  auto *mesh = _scene.create_node<ccl::Mesh>();
  ccl::array<ccl::Node *> used;
  bool needsUv = false, needsNormal = false, needsCoat = false,
       needsBrushed = false, catches = false;
  for (const int which : thing.surfaces) {
    used.push_back_slow(_materials.surface(which, hasColors, hasPlaceColors));
    const Surface &surface = _shot.surfaces[size_t(which)];
    needsUv = needsUv || !surface.slopes.empty() ||
              std::ranges::any_of(surface.maps,
                                  [](const auto &map) { return bool(map); });
    needsNormal = needsNormal || surface.map(PhPbrMap::Normal);
    needsCoat = needsCoat || (surface.coatWeight > 0.0f &&
                              surface.map(PhPbrMap::CoatNormal));
    needsBrushed = needsBrushed || surface.anisotropy > 0.0f;
    catches = catches || surface.kind == Surface::Kind::ShadowCatcher;
    if (surface.anisotropy > 0.0f &&
        surface.map(PhPbrMap::SpecularRoughnessAnisotropy))
      ++_leftOut["map of the way a surface is brushed"];
  }
  mesh->set_used_shaders(used);
  mesh->resize_mesh(static_cast<int>(vertices.size()),
                    static_cast<int>(triangles));
  auto *positions = mesh->get_position_for_write();
  auto *normals = mesh->attributes.add(ccl::ATTR_STD_VERTEX_NORMAL)
                      ->data_for_write<ccl::packed_normal>();
  for (size_t i = 0; i < vertices.size(); ++i) {
    positions[i] = phToCycles(vertices[i].position);
    const float3 normal = phToCycles(vertices[i].normal);
    normals[i] = ccl::packed_normal(ccl::len_squared(normal) > 0.0f
                                        ? ccl::normalize(normal)
                                        : make_float3(0.0f, 1.0f, 0.0f));
  }
  {
    int *corner = mesh->get_triangles().data();
    int *shader = mesh->get_shader().data();
    size_t at = 0;
    eachTriangle(from,
                 [&](const std::array<uint32_t, 3> &corners, uint32_t slot) {
                   for (size_t k = 0; k < 3; ++k)
                     corner[at * 3 + k] = static_cast<int>(corners[k]);
                   shader[at++] = static_cast<int>(slotOf(slot));
                 });
    std::fill_n(mesh->get_smooth().data(), triangles, true);
  }
  if (hasColors) {
    auto *colors = mesh->attributes
                       .add(ccl::ustring(PhCyclesNames::Color), ccl::TypeRGBA,
                            ccl::ATTR_ELEMENT_VERTEX)
                       ->data_for_write<ccl::float4>();
    for (size_t i = 0; i < vertices.size(); ++i) {
      const PhColor &color = vertices[i].color;
      colors[i] = ccl::make_float4(color.r, color.g, color.b, color.a);
    }
  }
  if (needsUv) {
    const auto add = [&](const char *name, const auto &uvAt) {
      auto *uv = mesh->attributes
                     .add(ccl::ustring(name), ccl::TypeFloat2,
                          ccl::ATTR_ELEMENT_VERTEX)
                     ->template data_for_write<ccl::float2>();
      for (size_t i = 0; i < vertices.size(); ++i)
        uv[i] = ccl::make_float2(uvAt(i).x(), uvAt(i).y());
    };
    const auto first = [&](size_t i) -> const PhVector2f & {
      return vertices[i].texCoord;
    };
    add(PhCyclesNames::FirstUv, first);
    if (from.hasSecondTexCoords())
      add(PhCyclesNames::SecondUv, [&](size_t i) -> const PhVector2f & {
        return from.secondTexCoords()[i];
      });
    else
      add(PhCyclesNames::SecondUv, first);
  }
  const auto liesBy = [&](PhPbrMap map) {
    return [&, map](uint32_t slot) -> const PhUvPlacement * {
      const Shot::Map &lies = surfaceIn(slot).map(map);
      return lies ? &lies.lies : nullptr;
    };
  };
  if (needsNormal)
    addTangents(*mesh, thing, PhCyclesNames::Normal, liesBy(PhPbrMap::Normal));
  if (needsCoat)
    addTangents(*mesh, thing, PhCyclesNames::CoatNormal,
                liesBy(PhPbrMap::CoatNormal));
  if (needsBrushed) {
    std::vector<PhUvPlacement> ways(thing.surfaces.size());
    for (size_t i = 0; i < ways.size(); ++i)
      ways[i].rotation =
          _shot.surfaces[size_t(thing.surfaces[i])].tangentRotation;
    addTangents(
        *mesh, thing, PhCyclesNames::Brushed,
        [&](uint32_t slot) { return &ways[slotOf(slot)]; }, true);
  }
  mesh->tag_triangles_modified();
  mesh->tag_shader_modified();
  mesh->tag_smooth_modified();

  for (const Shot::Place &place : thing.places) {
    ccl::Object *object = put(mesh, toCycles(place.toWorld));
    object->set_visibility(visibleAs(thing.isSeen, thing.castsShadows));
    object->set_color(phToCycles(place.color));
    object->set_alpha(place.color.a);
    object->set_is_shadow_catcher(catches);
  }
}

// ── Fur ──────────────────────────────────────────────────────────────────────

void Filling::add(const Shot::Strands &strands) {
  const size_t each = strands.pointsOfEach;
  const size_t count = strands.colors.size();
  if (each < 2 || count == 0 || strands.points.size() < count * each)
    return;
  auto *hair = _scene.create_node<ccl::Hair>();
  hair->curve_shape = ccl::CURVE_THICK;
  paint(*hair, {_materials.strands(strands)});
  hair->resize_curves(static_cast<int>(count), static_cast<int>(count * each));
  auto *points = hair->attributes.find(ccl::ATTR_STD_POSITION)
                     ->data_for_write<ccl::packed_float3>();
  float *radius =
      hair->attributes.find(ccl::ATTR_STD_RADIUS)->data_for_write<float>();
  auto *colors = hair->attributes
                     .add(ccl::ustring(PhCyclesNames::Strand), ccl::TypeRGBA,
                          ccl::ATTR_ELEMENT_CURVE_KEY)
                     ->data_for_write<ccl::float4>();
  int *first = hair->get_curve_first_key().data();
  int *shader = hair->get_curve_shader().data();
  const PhFurMaterial3d::Look &look = strands.look;
  for (size_t i = 0; i < count; ++i) {
    first[i] = static_cast<int>(i * each);
    shader[i] = 0;
    const PhVector3f &tint = strands.colors[i];
    for (size_t k = 0; k < each; ++k) {
      const size_t at = i * each + k;
      const PhVector4f &point = strands.points[at];
      points[at] = make_float3(point.x(), point.y(), point.z());
      radius[at] = 0.5f * point.w();
      // As the engine has it (fur.frag.hlsl).
      const float along = float(k) / float(each - 1);
      const float part = std::clamp((along - look.tipStart) /
                                        std::max(1.0f - look.tipStart, 1e-3f),
                                    0.0f, 1.0f);
      const auto color = [&](float root, float tip, float times) {
        const float seen =
            std::clamp(std::lerp(root, tip, part) * times, 0.0f, 1.0f);
        return std::clamp(std::pow(seen, 2.2f), 0.001f, 0.98f);
      };
      colors[at] = ccl::make_float4(
          color(look.rootColor.r, look.tipColor.r, tint.x()),
          color(look.rootColor.g, look.tipColor.g, tint.y()),
          color(look.rootColor.b, look.tipColor.b, tint.z()), 1.0f);
    }
  }
  hair->tag_curve_first_key_modified();
  hair->tag_curve_shader_modified();
  put(hair, ccl::transform_identity())
      ->set_visibility(visibleAs(strands.isSeen, strands.castsShadows));
}

// ── Smoke ────────────────────────────────────────────────────────────────────

// Three numbers a cell, over a box of 0 to 1 each way.
class Cells : public ccl::VDBImageLoader {
public:
  Cells(const char *name, const std::array<uint32_t, 3> &cells,
        const std::vector<float> &values)
      : VDBImageLoader(name, 0.0f) {
    // The first cell's middle is half a cell in.
    ccl::Transform half = ccl::transform_translate(
        make_float3(-0.5f / float(cells[0]), -0.5f / float(cells[1]),
                    -0.5f / float(cells[2])));
    grid_from_dense_voxels(cells[0], cells[1], cells[2], 3, values.data(),
                           half);
  }
};

void Filling::add(const Shot::Smoke &smoke) {
  const size_t count = smoke.smoke.size();
  const PhVolumeLook &look = smoke.look;
  const auto lightOf = [](float seen) {
    return std::pow(std::max(seen, 0.0f), 2.2f);
  };
  const std::array<float, 3> tint = {lightOf(look.tint.r), lightOf(look.tint.g),
                                     lightOf(look.tint.b)};
  // A stretched box hides as much as before.
  const Eigen::Matrix3f axes = smoke.toWorld.toEigen().topLeftCorner<3, 3>();
  const float stretched =
      std::max(std::cbrt(std::abs(axes.determinant())), 1e-6f);
  std::vector<float> scatter(count * 3), absorb(count * 3), flame;
  for (size_t i = 0; i < count; ++i) {
    const auto &cell = smoke.smoke[i];
    const float thick = std::max(cell[3], 0.0f) * look.opacity / stretched;
    for (size_t k = 0; k < 3; ++k) {
      const float color =
          cell[3] > 1e-6f ? std::clamp(cell[k] / cell[3] * tint[k], 0.0f, 1.0f)
                          : 0.0f;
      scatter[i * 3 + k] = thick * color;
      absorb[i * 3 + k] = thick * (1.0f - color);
    }
  }
  if (smoke.heat.size() == count && look.flame > 0.0f) {
    flame.resize(count * 3);
    const float warmth =
        1.0f / std::max(look.flameHeat.y() - look.flameHeat.x(), 1e-4f);
    for (size_t i = 0; i < count; ++i) {
      const float hot =
          std::clamp((smoke.heat[i] - look.flameHeat.x()) * warmth, 0.0f, 1.0f);
      if (hot <= 0.0f)
        continue;
      const PhColor color = look.flameColors.color(hot);
      const float much = look.flame * color.a / stretched;
      flame[i * 3] = lightOf(color.r) * much;
      flame[i * 3 + 1] = lightOf(color.g) * much;
      flame[i * 3 + 2] = lightOf(color.b) * much;
    }
  }

  auto *volume = _scene.create_node<ccl::Volume>();
  paint(*volume, {_materials.smoke(smoke)});
  const auto add = [&](const char *name, const std::vector<float> &values) {
    if (values.empty())
      return;
    ccl::Attribute *attribute = volume->attributes.add(
        ccl::ustring(name), ccl::TypeVector, ccl::ATTR_ELEMENT_VOXEL);
    attribute->data_voxel_for_write() = _scene.image_manager->add_image(
        ccl::make_unique<Cells>(name, smoke.cells, values), ccl::ImageParams());
  };
  add("ph_scatter", scatter);
  add("ph_absorb", absorb);
  add("ph_flame", flame);
  // Its box is round its middle.
  const ccl::Transform box =
      toCycles(smoke.toWorld) *
      ccl::transform_translate(phToCycles(smoke.size) * -0.5f) *
      ccl::transform_scale(phToCycles(smoke.size));
  put(volume, box)->set_visibility(visibleAs(smoke.isSeen, smoke.castsShadows));
}

// ── Lights ───────────────────────────────────────────────────────────────────

void Filling::add(const Shot::Light &from) {
  const PhLightRenderData &data = from.light;
  const float3 color = phToCycles(data.color) * data.intensity;
  if (ccl::is_zero(color))
    return;
  // They shine against the third axis of their frame.
  const float3 back = -ccl::normalize(phToCycles(data.direction));
  const float3 at = phToCycles(data.position);
  float3 x, y;
  ccl::make_orthonormals(back, &x, &y);
  ccl::Light *light = nullptr;
  // Their strength is of all they give off, and the engine's of what goes one
  // way.
  switch (data.kind) {
  case PhLightKind::Directional: {
    auto *sun = _scene.create_node<ccl::SunLight>();
    sun->set_angle(2.0f * std::atan(std::max(data.size, 0.0f)));
    sun->set_strength(color);
    light = sun;
    break;
  }
  case PhLightKind::Point: {
    auto *point = _scene.create_node<ccl::PointLight>();
    point->set_radius(std::max(data.size, 0.0f));
    point->set_strength(color * (4.0f * kPi));
    light = point;
    break;
  }
  case PhLightKind::Spot: {
    auto *spot = _scene.create_node<ccl::SpotLight>();
    spot->set_radius(std::max(data.size, 0.0f));
    spot->set_angle(2.0f * std::acos(std::clamp(data.cosOuter, -1.0f, 1.0f)));
    spot->set_smooth(std::clamp((data.cosInner - data.cosOuter) /
                                    std::max(1.0f - data.cosOuter, 1e-5f),
                                1e-3f, 1.0f));
    spot->set_strength(color * (4.0f * kPi));
    light = spot;
    break;
  }
  case PhLightKind::Rectangle:
  case PhLightKind::Disk: {
    const float3 across = phToCycles(data.halfAcross),
                 up = phToCycles(data.halfUp);
    x = ccl::normalize(across);
    y = ccl::normalize(up);
    for (int side = 0; side < (data.twoSided ? 2 : 1); ++side) {
      auto *area = _scene.create_node<ccl::AreaLight>();
      area->set_sizeu(2.0f * ccl::len(across));
      area->set_sizev(2.0f * ccl::len(up));
      area->set_ellipse(data.kind == PhLightKind::Disk);
      area->set_strength(color * kPi);
      if (side == 1) {
        area->set_cast_shadow(from.castsShadows);
        area->set_use_mis(true);
        paint(*area, {_materials.light(from.picture)});
        putLamp(area, frame(x, y, -back, at));
      } else {
        light = area;
      }
    }
    break;
  }
  case PhLightKind::Projector:
  case PhLightKind::PanoramicProjector:
  case PhLightKind::Decal:
    ++_leftOut["projector"];
    return;
  }
  light->set_cast_shadow(from.castsShadows);
  light->set_use_mis(true);
  paint(*light, {_materials.light(from.picture)});
  putLamp(light, frame(x, y, back, at));
}

void Filling::addSky() {
  const Shot::Sky &sky = _shot.sky;
  _materials.sky();
  _scene.background->set_transparent(!sky.isSeen);
  _scene.background->tag_update(&_scene);
  if (ccl::is_zero(phToCycles(sky.color)) || sky.lights <= 0.0f)
    return;
  auto *light = _scene.create_node<ccl::BackgroundLight>();
  light->set_use_mis(true);
  paint(*light, {_scene.default_background});
  ccl::Object *round = put(light, ccl::transform_identity());
  round->set_visibility(visibleAs(true, true));
  round->set_is_shadow_catcher(true);
}

// ── The camera ───────────────────────────────────────────────────────────────

void Filling::look() {
  const Shot::Camera &from = _shot.camera;
  ccl::Camera &camera = *_scene.camera;
  camera.set_full_width(_shot.width);
  camera.set_full_height(_shot.height);
  camera.set_camera_type(from.isOrthographic ? ccl::CAMERA_ORTHOGRAPHIC
                                             : ccl::CAMERA_PERSPECTIVE);
  // At a right angle what it shows is as wide as it is a metre ahead.
  camera.set_fov(0.5f * kPi);
  camera.viewplane.left = from.left;
  camera.viewplane.right = from.rightSide;
  camera.viewplane.bottom = from.bottom;
  camera.viewplane.top = from.top;
  camera.set_matrix(frame(phToCycles(from.right), phToCycles(from.up),
                          phToCycles(from.ahead), phToCycles(from.position)));
  camera.set_nearclip(from.nearest);
  camera.set_farclip(from.farthest);
  if (from.apertureRadius > 0.0f && !from.isOrthographic) {
    // Its longer side is as large as the lens.
    const float wide = std::clamp(from.bokehAspect, 0.25f, 4.0f);
    camera.set_aperturesize(from.apertureRadius / std::max(wide, 1.0f));
    camera.set_aperture_ratio(1.0f / wide);
    camera.set_focaldistance(from.focus);
  }
  camera.need_flags_update = true;
  camera.need_device_update = true;
}
} // namespace

void phFillCyclesScene(const PhSceneShot &shot, const PhShotQuality &quality,
                       bool onGpu, ccl::Scene &scene,
                       std::map<std::string, int> &leftOut) {
  Filling(shot, scene, leftOut).fill();

  auto *pass = scene.create_node<ccl::Pass>();
  pass->set_name(ccl::ustring("combined"));
  pass->set_type(ccl::PASS_COMBINED);
  scene.film->set_use_approximate_shadow_catcher(true);

  ccl::Integrator &integrator = *scene.integrator;
  integrator.set_seed(quality.seed * 7919);
  integrator.set_max_bounce(12);
  integrator.set_max_diffuse_bounce(4);
  integrator.set_max_glossy_bounce(4);
  integrator.set_max_transmission_bounce(12);
  integrator.set_max_volume_bounce(4);
  integrator.set_transparent_max_bounce(32);
  // What a mirror or a lens gathers on something dull is found by luck alone,
  // which shows as sparks.
  integrator.set_caustics_refractive(false);
  integrator.set_filter_glossy(1.0f);
  integrator.set_sample_clamp_indirect(10.0f);
  // No more rays where there is no noise left.
  integrator.set_use_adaptive_sampling(quality.rays >= 32);
  integrator.set_adaptive_threshold(0.01f);
  integrator.set_use_denoise(quality.denoise);
  integrator.set_denoiser_type(ccl::DENOISER_OPENIMAGEDENOISE);
  integrator.set_denoise_use_gpu(onGpu);
}
