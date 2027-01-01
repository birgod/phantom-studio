#include "PhUsdStageWriter.hpp"

#include "codec/3d/Ph3dClip.hpp"
#include "core/PhMesh3d.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhAnimationComponent3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshCopiesComponent3d.hpp"
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhMorphTargetsComponent3d.hpp"
#include "scene/3d/components/PhMovingMeshComponent3d.hpp"
#include "scene/3d/components/PhSkinComponent3d.hpp"
#include "scene/3d/components/physics/PhActuatorComponent3d.hpp"
#include "scene/3d/components/physics/PhColliderComponent3d.hpp"
#include "scene/3d/components/physics/PhJointComponent3d.hpp"
#include "scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "PhUsdMaterialWriter.hpp"
#include "PhUsdNames.hpp"
#include "PhUsdPhysicsWriter.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <span>
#include <tuple>
#include <vector>

#include <pxr/base/gf/camera.h>
#include <pxr/usd/kind/registry.h>
#include <pxr/usd/usd/modelAPI.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/pointInstancer.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/subset.h>
#include <pxr/usd/usdGeom/xform.h>
#include <pxr/usd/usdLux/diskLight.h>
#include <pxr/usd/usdLux/distantLight.h>
#include <pxr/usd/usdLux/rectLight.h>
#include <pxr/usd/usdLux/shadowAPI.h>
#include <pxr/usd/usdLux/shapingAPI.h>
#include <pxr/usd/usdLux/sphereLight.h>
#include <pxr/usd/usdShade/materialBindingAPI.h>

using namespace pxr;

namespace {

GfVec3f vec(const Eigen::Vector3f &v) { return GfVec3f(v.x(), v.y(), v.z()); }

void place(const UsdGeomXformable &prim, const Ph3dPose &pose) {
  if (!pose.position.isZero())
    prim.AddTranslateOp().Set(
        GfVec3d(pose.position.x(), pose.position.y(), pose.position.z()));
  const PhQuaternionf &q = pose.rotation;
  if (std::abs(q.w()) < 1.0f - 1.0e-7f)
    prim.AddOrientOp().Set(GfQuatf(q.w(), q.x(), q.y(), q.z()));
  if (pose.scale.x() != 1.0f || pose.scale.y() != 1.0f ||
      pose.scale.z() != 1.0f)
    prim.AddScaleOp().Set(
        GfVec3f(pose.scale.x(), pose.scale.y(), pose.scale.z()));
}

// A run of triangles that one material is on.
struct Part {
  uint32_t slot = 0;
  std::vector<int> faces; // of the mesh as it is written
};

// The corners of the triangles that are drawn, facing out in a right-handed
// frame, and which part each triangle is of.
std::vector<int> cornersOf(const PhMesh3d &mesh, std::vector<Part> &parts) {
  std::vector<uint32_t> indices(mesh.indexCount());
  if (!indices.empty())
    std::memcpy(indices.data(), mesh.indexData().data(),
                indices.size() * sizeof(uint32_t));
  else
    for (uint32_t i = 0; i < mesh.vertexCount(); ++i)
      indices.push_back(i);
  std::vector<PhMesh3d::PhSubMesh3d> runs = mesh.subMeshes();
  if (runs.empty())
    runs.push_back({0, static_cast<uint32_t>(indices.size()), 0, 0});

  std::vector<int> corners;
  for (const PhMesh3d::PhSubMesh3d &run : runs) {
    auto part = std::ranges::find(parts, run.materialSlotIndex, &Part::slot);
    if (part == parts.end())
      part = parts.insert(parts.end(), Part{run.materialSlotIndex, {}});
    const size_t end = std::min<size_t>(indices.size(), size_t(run.firstIndex) +
                                                            run.indexCount);
    for (size_t i = run.firstIndex; i + 2 < end; i += 3) {
      part->faces.push_back(static_cast<int>(corners.size() / 3));
      for (const size_t corner : {i, i + 2, i + 1})
        corners.push_back(static_cast<int>(indices[corner]) + run.vertexOffset);
    }
  }
  return corners;
}

void writePoints(const PhMesh3d &mesh, const std::vector<int> &corners,
                 const UsdGeomMesh &to) {
  const auto vertices = mesh.vertices();
  VtVec3fArray points(vertices.size());
  for (size_t i = 0; i < vertices.size(); ++i)
    points[i] = vec(phUsdOutOf(vertices[i].position));
  VtVec3fArray extent;
  UsdGeomPointBased::ComputeExtent(points, &extent);
  to.CreatePointsAttr().Set(points);
  to.CreateExtentAttr().Set(extent);
  to.CreateFaceVertexCountsAttr().Set(VtIntArray(corners.size() / 3, 3));
  to.CreateFaceVertexIndicesAttr().Set(
      VtIntArray(corners.begin(), corners.end()));
  to.CreateSubdivisionSchemeAttr().Set(UsdGeomTokens->none);
}

class StageWriter {
public:
  StageWriter(const PhUsdStageWriting &options,
              std::map<std::string, int> &leftOut)
      : _stage(UsdStage::CreateInMemory()),
        _root(SdfPath::AbsoluteRootPath().AppendChild(
            TfToken(phUsdNameOf(options.name)))),
        _leftOut(leftOut),
        _materials(_stage, _root.AppendChild(TfToken("Materials")),
                   options.pictures, options.from, leftOut),
        _physics(_stage, _root, leftOut) {}

  UsdStageRefPtr write(const PhNode3d &root) {
    UsdGeomSetStageUpAxis(_stage, UsdGeomTokens->y);
    UsdGeomSetStageMetersPerUnit(_stage, 1.0);
    const auto top = UsdGeomXform::Define(_stage, _root);
    UsdModelAPI(top.GetPrim()).SetKind(KindTokens->component);
    _stage->SetDefaultPrim(top.GetPrim());
    // Names of their own come first.
    _stage->DefinePrim(_root.AppendChild(TfToken("Materials")),
                       TfToken("Scope"));

    count(root);
    if (root.parent()) {
      const PhTransformf at(root.worldMatrix());
      visit(root, _root, &at);
    } else {
      addContents(root, _root);
      for (const PhNode3d *child : root.children())
        visit(*child, _root, nullptr, PhUsdPhysicsWriter::isBody(root));
    }
    _physics.finish();
    return _stage;
  }

private:
  static bool isWritten(const PhNode3d &node) {
    return node.isActive() && !node.hasFlag(PhNodeFlag::EditorOnly);
  }
  static bool isOn(const PhComponent *component) {
    return component && component->isEnabled() &&
           !component->hasFlag(PhComponentFlag::EditorOnly);
  }

  // A disk of two sizes, which a stage has only as a scale.
  static bool isEllipse(const PhLightComponent3d *light) {
    return isOn(light) &&
           light->lightType() == PhLightComponent3d::LightType::Disk &&
           light->areaWidth() > 0.0f &&
           light->areaWidth() != light->areaHeight();
  }

  // The mesh a node draws, as it stands.
  static std::shared_ptr<PhMesh3d> meshOf(const PhNode3d &node) {
    const auto *mesh = node.getComponent<PhMeshComponent3d>();
    if (!isOn(mesh) || !isOn(node.getComponent<PhMeshRendererComponent3d>()))
      return nullptr;
    PhMesh3dResource *drawn = mesh->drawnMesh();
    auto shown = drawn ? drawn->mesh() : nullptr;
    return shown && shown->isValid() &&
                   shown->topology() == PhMesh3d::Topology::Triangles
               ? shown
               : nullptr;
  }

  // How many nodes draw each mesh: what several do is written once.
  void count(const PhNode3d &node) {
    if (!isWritten(node))
      return;
    if (const auto mesh = meshOf(node))
      ++_uses[mesh];
    for (const PhNode3d *child : node.children())
      count(*child);
  }

  // `carried`: a body is above it.
  void visit(const PhNode3d &node, const SdfPath &parent,
             const PhTransformf *at = nullptr, bool carried = false) {
    if (!isWritten(node))
      return;
    const SdfPath path = phUsdFreePath(_stage, parent, node.name());
    // One thing alone is its node's prim; else it is under it, for what is
    // drawn has nothing under it in a stage.
    const bool alone =
        contentsOf(node) == 1 && !PhUsdPhysicsWriter::collides(node) &&
        !isEllipse(node.getComponent<PhLightComponent3d>()) &&
        std::ranges::none_of(node.children(), [](const PhNode3d *child) {
          return isWritten(*child);
        });
    if (alone)
      addContents(node, path, true);
    else
      UsdGeomXform::Define(_stage, path);
    const UsdPrim prim = _stage->GetPrimAtPath(path);
    const bool isBody = PhUsdPhysicsWriter::isBody(node);
    if (carried && isBody) {
      // A stage has no body move with another: it stands in the world.
      const UsdGeomXformable own(prim);
      phUsdPlace(own, phUsdOutOf(node.worldMatrix().toEigen()));
      own.SetResetXformStack(true);
    } else {
      phUsdPlace(UsdGeomXformable(prim), at ? *at : node.transform());
    }
    if (path.GetName() != node.name())
      prim.SetDisplayName(node.name());
    if (!alone)
      addContents(node, path);
    else
      _physics.add(node, path);
    for (const PhNode3d *child : node.children())
      visit(*child, path, nullptr, carried || isBody);
  }

  static int contentsOf(const PhNode3d &node) {
    return (meshOf(node) ? 1 : 0) +
           (isOn(node.getComponent<PhMeshCopiesComponent3d>()) ? 1 : 0) +
           (isOn(node.getComponent<PhCameraComponent3d>()) ? 1 : 0) +
           (isOn(node.getComponent<PhLightComponent3d>()) ? 1 : 0);
  }

  // What a node shows, at `path` itself or under it.
  void addContents(const PhNode3d &node, const SdfPath &path,
                   bool itself = false) {
    const auto pathOf = [&](const char *name) {
      return itself ? path : phUsdFreePath(_stage, path, name);
    };
    if (const auto mesh = meshOf(node)) {
      const auto materials =
          node.getComponent<PhMeshRendererComponent3d>()->materials();
      addMesh(mesh, materials, pathOf("Mesh"));
    }
    if (const auto *copies = node.getComponent<PhMeshCopiesComponent3d>();
        isOn(copies))
      addCopies(node, *copies, pathOf("Copies"));
    if (const auto *camera = node.getComponent<PhCameraComponent3d>();
        isOn(camera))
      addCamera(*camera, pathOf("Camera"));
    if (const auto *light = node.getComponent<PhLightComponent3d>();
        isOn(light))
      addLight(*light, pathOf("Light"));
    for (const auto *component : node.getComponents<PhComponent3d>())
      if (isOn(component))
        note(node, *component);
    if (!itself)
      _physics.add(node, path);
  }

  void note(const PhNode3d &node, const PhComponent3d &component) {
    const auto is = [&]<typename... Kinds>() {
      return (... || (dynamic_cast<const Kinds *>(&component) != nullptr));
    };
    if (is.template operator()<
            PhMeshRendererComponent3d, PhMeshCopiesComponent3d,
            PhCameraComponent3d, PhLightComponent3d, PhMeshModifierComponent3d,
            PhRigidBodyComponent3d, PhColliderComponent3d, PhJointComponent3d,
            PhActuatorComponent3d, PhPhysicsWorldComponent3d>())
      return;
    if (dynamic_cast<const PhMeshComponent3d *>(&component)) {
      if (!meshOf(node) && isOn(node.getComponent<PhMeshRendererComponent3d>()))
        ++_leftOut["mesh of lines, or of nothing"];
      return;
    }
    // Its mesh is there as it stands.
    if (is.template operator()<PhSkinComponent3d, PhMorphTargetsComponent3d,
                               PhMovingMeshComponent3d>()) {
      ++_leftOut["skeleton, blend shapes or motion, whose mesh is written as "
                 "it stands"];
      return;
    }
    if (is.template operator()<PhAnimationComponent3d>()) {
      ++_leftOut["animation"];
      return;
    }
    const PhTypeInfo *type = component.typeInfo();
    ++_leftOut[type ? type->name() : std::string("component")];
  }

  void addMesh(const std::shared_ptr<PhMesh3d> &mesh,
               const std::vector<std::shared_ptr<PhMaterial3dResource>> &with,
               const SdfPath &path, bool colorIsGiven = false) {
    std::vector<Part> parts;
    const std::vector<int> corners = cornersOf(*mesh, parts);
    const auto materialOf = [&](const Part &part) {
      return part.slot < with.size() ? with[part.slot] : nullptr;
    };
    const auto isWhite = [](const PhColor &color) {
      return color.r == 1.0f && color.g == 1.0f && color.b == 1.0f;
    };
    const auto vertices = mesh->vertices();
    const bool colored = std::ranges::any_of(
        vertices, [&](const auto &vertex) { return !isWhite(vertex.color); });

    // The colours of the vertices, with those of the materials in them.
    std::vector<PhUsdTint> tints;
    for (const Part &part : parts)
      tints.push_back(PhUsdMaterialWriter::tintOf(materialOf(part).get()));

    UsdGeomMesh to;
    const Written key{mesh, colored ? tints : std::vector<PhUsdTint>()};
    const auto shared = std::ranges::find(_written, key, &Shared::of);
    if (shared != _written.end()) {
      to = UsdGeomMesh::Define(_stage, path);
      to.GetPrim().GetReferences().AddInternalReference(shared->path);
    } else {
      SdfPath at = path;
      if (_uses[mesh] > 1) {
        // Drawn nowhere itself: what is under a class is only there to be
        // referred to.
        if (_library.IsEmpty()) {
          _library = phUsdFreePath(_stage, SdfPath::AbsoluteRootPath(),
                                   "SharedMeshes");
          _stage->CreateClassPrim(_library);
        }
        at = phUsdFreePath(_stage, _library, path.GetName());
        _written.push_back({key, at});
      }
      to = UsdGeomMesh::Define(_stage, at);
      writePoints(*mesh, corners, to);
      writeLooks(*mesh, corners, parts, key.tints, to);
      if (at != path) {
        to = UsdGeomMesh::Define(_stage, path);
        to.GetPrim().GetReferences().AddInternalReference(at);
      }
    }

    bool doubleSided = false;
    for (const Part &part : parts) {
      const auto material = materialOf(part);
      if (const auto *surface =
              dynamic_cast<const PhSurfaceMaterial3dResource *>(material.get()))
        doubleSided |= surface->doubleSided();
      const bool pictured = PhUsdMaterialWriter::hasColorMap(material.get());
      if (colored && pictured)
        ++_leftOut["colours of vertices under a picture"];
      const UsdShadeMaterial made =
          _materials.write(material, (colored || colorIsGiven) && !pictured);
      if (!made)
        continue;
      const UsdPrim on =
          parts.size() == 1
              ? to.GetPrim()
              : _stage->OverridePrim(path.AppendChild(partName(part)));
      UsdShadeMaterialBindingAPI::Apply(on).Bind(made);
    }
    if (doubleSided)
      to.CreateDoubleSidedAttr().Set(true);
  }

  static TfToken partName(const Part &part) {
    return TfToken("Part_" + std::to_string(part.slot));
  }

  void writeLooks(const PhMesh3d &mesh, const std::vector<int> &corners,
                  const std::vector<Part> &parts,
                  const std::vector<PhUsdTint> &tints, UsdGeomMesh &to) {
    const auto vertices = mesh.vertices();
    VtVec3fArray normals(vertices.size());
    VtVec2fArray places(vertices.size());
    bool placed = false;
    for (size_t i = 0; i < vertices.size(); ++i) {
      normals[i] = vec(phUsdOutOf(vertices[i].normal));
      const PhVector2f &uv = vertices[i].texCoord;
      places[i] = GfVec2f(uv.x(), 1.0f - uv.y());
      placed |= uv.x() != 0.0f || uv.y() != 0.0f;
    }
    to.CreateNormalsAttr().Set(normals);
    to.SetNormalsInterpolation(UsdGeomTokens->vertex);
    const UsdGeomPrimvarsAPI primvars(to);
    if (placed)
      primvars
          .CreatePrimvar(TfToken("st"), SdfValueTypeNames->TexCoord2fArray,
                         UsdGeomTokens->vertex)
          .Set(places);
    if (mesh.hasSecondTexCoords()) {
      VtVec2fArray second;
      second.reserve(vertices.size());
      for (const PhVector2f &uv : mesh.secondTexCoords())
        second.push_back(GfVec2f(uv.x(), 1.0f - uv.y()));
      primvars
          .CreatePrimvar(TfToken("st1"), SdfValueTypeNames->TexCoord2fArray,
                         UsdGeomTokens->vertex)
          .Set(second);
    }
    if (!tints.empty()) {
      VtVec3fArray colors(vertices.size(), GfVec3f(1.0f));
      for (size_t p = 0; p < parts.size(); ++p)
        for (const int face : parts[p].faces)
          for (int corner = 0; corner < 3; ++corner) {
            const size_t vertex = corners[face * 3 + corner];
            if (vertex >= vertices.size())
              continue;
            colors[vertex] = tints[p].of(vertices[vertex].color);
          }
      to.CreateDisplayColorPrimvar(UsdGeomTokens->vertex).Set(colors);
    }
    if (parts.size() < 2)
      return;
    for (const Part &part : parts)
      UsdGeomSubset::CreateGeomSubset(
          to, partName(part), UsdGeomTokens->face,
          VtIntArray(part.faces.begin(), part.faces.end()),
          UsdShadeTokens->materialBind, UsdGeomTokens->partition);
  }

  // One of the meshes of what is copied, as it is written.
  struct Copied {
    std::shared_ptr<PhMesh3d> mesh;
    Eigen::Matrix4f own; // from it to the copy, out of the engine's frame
    std::vector<Part> parts;
    std::vector<std::shared_ptr<PhMaterial3dResource>> materials;
  };

  std::vector<Copied>
  copiedOf(const std::vector<PhMeshCopiesComponent3d::Part> &shape) {
    std::vector<Copied> all;
    for (const PhMeshCopiesComponent3d::Part &from : shape) {
      auto mesh = from.mesh ? from.mesh->mesh() : nullptr;
      if (!mesh || !mesh->isValid() ||
          mesh->topology() != PhMesh3d::Topology::Triangles) {
        ++_leftOut["mesh of lines, or of nothing"];
        continue;
      }
      Copied to{std::move(mesh),
                phUsdOutOf(Eigen::Matrix4f(from.own.toEigen())),
                {},
                from.materials};
      cornersOf(*to.mesh, to.parts);
      // A slot without one is drawn with the first.
      if (!to.materials.empty())
        for (const Part &part : to.parts) {
          if (part.slot >= to.materials.size())
            to.materials.resize(part.slot + 1);
          if (!to.materials[part.slot])
            to.materials[part.slot] = to.materials[0];
        }
      all.push_back(std::move(to));
    }
    return all;
  }

  void addCopies(const PhNode3d &node, const PhMeshCopiesComponent3d &from,
                 const SdfPath &path) {
    std::vector<std::vector<Copied>> shapes;
    for (const auto &shape : from.copiedShapes())
      shapes.push_back(copiedOf(shape));
    const PhMeshCopiesComponent3d::Places &places = from.places();
    const auto to = UsdGeomPointInstancer::Define(_stage, path);
    if (!places.areKnown) {
      ++_leftOut["copies whose places only the GPU knows"];
      return;
    }
    if (std::ranges::all_of(shapes, &std::vector<Copied>::empty))
      return;
    const Eigen::Matrix4f home = node.worldMatrix().toEigen().inverse();
    VtIntArray which;
    VtVec3fArray positions;
    VtQuathArray turns;
    VtVec3fArray scales;
    VtVec3fArray colors;
    bool colored = false;
    for (size_t i = 0; i < places.copies.size(); ++i) {
      const PhMeshCopy &copy = places.copies[i];
      Eigen::Matrix4f at = Eigen::Matrix4f::Identity();
      at.topRows<3>() =
          Eigen::Map<const Eigen::Matrix<float, 3, 4, Eigen::RowMajor>>(
              copy.rows);
      if (at.topLeftCorner<3, 3>().isZero(0.0f))
        continue; // one that is not shown
      Ph3dPose pose;
      if (!ph3dPose(phUsdOutOf(Eigen::Matrix4f(home * at)).cast<double>(),
                    pose))
        ++_leftOut["shear of a copy"];
      which.push_back(
          i < places.shapes.size() ? static_cast<int>(places.shapes[i]) : 0);
      positions.push_back(
          GfVec3f(pose.position.x(), pose.position.y(), pose.position.z()));
      const PhQuaternionf &q = pose.rotation;
      turns.push_back(
          GfQuath(GfHalf(q.w()), GfHalf(q.x()), GfHalf(q.y()), GfHalf(q.z())));
      scales.push_back(GfVec3f(pose.scale.x(), pose.scale.y(), pose.scale.z()));
      colors.push_back(GfVec3f(copy.color[0], copy.color[1], copy.color[2]));
      colored |= colors.back() != GfVec3f(1.0f);
    }
    SdfPathVector prototypes;
    bool anyColored = false;
    for (size_t i = 0; i < shapes.size(); ++i) {
      const bool tinted =
          colored && tintCopies(shapes[i], which, static_cast<int>(i), colors);
      anyColored |= tinted;
      prototypes.push_back(addPrototype(shapes[i], path, tinted));
    }
    to.CreatePrototypesRel().SetTargets(prototypes);
    to.CreateProtoIndicesAttr().Set(which);
    to.CreatePositionsAttr().Set(positions);
    to.CreateOrientationsAttr().Set(turns);
    to.CreateScalesAttr().Set(scales);
    if (anyColored)
      UsdGeomPrimvarsAPI(to)
          .CreatePrimvar(UsdGeomTokens->primvarsDisplayColor,
                         SdfValueTypeNames->Color3fArray, UsdGeomTokens->vertex)
          .Set(colors);
  }

  // One mesh where the copy is, or several under one prim.
  SdfPath addPrototype(const std::vector<Copied> &shape, const SdfPath &under,
                       bool tinted) {
    const SdfPath path = phUsdFreePath(_stage, under, "Prototype");
    if (shape.size() == 1 && shape[0].own.isIdentity(0.0f)) {
      addMesh(shape[0].mesh, shape[0].materials, path, tinted);
      return path;
    }
    UsdGeomXform::Define(_stage, path);
    for (const Copied &each : shape) {
      const SdfPath at = phUsdFreePath(_stage, path, "Mesh");
      addMesh(each.mesh, each.materials, at, tinted);
      phUsdPlace(UsdGeomXformable(_stage->GetPrimAtPath(at)), each.own);
    }
    return path;
  }

  // Puts the colour of the shape's material in that of each copy of it, which
  // is all of the colour there. False when a stage has no place for the copies'
  // colours, which are white then.
  bool tintCopies(const std::vector<Copied> &shape, const VtIntArray &which,
                  int number, VtVec3fArray &colors) {
    const auto each = [&](auto &&change) {
      for (size_t i = 0; i < colors.size(); ++i)
        if (which[i] == number)
          change(colors[i]);
    };
    bool any = false;
    each([&](const GfVec3f &color) { any |= color != GfVec3f(1.0f); });
    const auto leave = [&](const char *what) {
      if (any && what)
        ++_leftOut[what];
      each([](GfVec3f &color) { color = GfVec3f(1.0f); });
      return false;
    };
    std::vector<GfVec3f> tints;
    for (const Copied &of : shape) {
      if (std::ranges::any_of(of.mesh->vertices(), [](const auto &vertex) {
            const PhColor &color = vertex.color;
            return color.r != 1.0f || color.g != 1.0f || color.b != 1.0f;
          }))
        return leave("colours of copies whose vertices have their own");
      for (const Part &part : of.parts) {
        const auto material =
            part.slot < of.materials.size() ? of.materials[part.slot] : nullptr;
        if (PhUsdMaterialWriter::hasColorMap(material.get()))
          return leave("colours of copies under a picture");
        // A copy's own colour is light, whatever it is copied in.
        tints.push_back(PhUsdMaterialWriter::tintOf(material.get()).color);
      }
    }
    if (tints.empty())
      return leave(nullptr);
    if (std::ranges::any_of(
            tints, [&](const GfVec3f &tint) { return tint != tints[0]; }))
      return leave("colours of copies in more than one material");
    each([&](GfVec3f &color) { color = GfCompMult(color, tints[0]); });
    return true;
  }

  void addCamera(const PhCameraComponent3d &from, const SdfPath &path) {
    const auto to = UsdGeomCamera::Define(_stage, path);
    GfCamera camera;
    const float aspect = std::max(from.aspectRatio(), 1.0e-3f);
    if (from.projectionType() ==
        PhCameraComponent3d::ProjectionType::Orthographic) {
      camera.SetProjection(GfCamera::Orthographic);
      // Its apertures are in tenths of the stage's unit.
      const PhMatrix4f projection = from.projectionMatrix();
      camera.SetHorizontalAperture(20.0f / std::abs(projection(0, 0)));
      camera.SetVerticalAperture(20.0f / std::abs(projection(1, 1)));
    } else {
      // As much as a full frame of film sees, as wide.
      constexpr float kWidth = 36.0f;
      const float height = kWidth / aspect;
      const float half =
          0.5f * from.fieldOfView() * std::numbers::pi_v<float> / 180.0f;
      camera.SetHorizontalAperture(kWidth);
      camera.SetVerticalAperture(height);
      camera.SetFocalLength(0.5f * height / std::tan(half));
      const PhVector2f shift = from.lensShift();
      camera.SetHorizontalApertureOffset(0.5f * shift.x() * kWidth);
      camera.SetVerticalApertureOffset(0.5f * shift.y() * height);
    }
    camera.SetClippingRange(GfRange1f(from.nearPlane(), from.farPlane()));
    to.CreateProjectionAttr().Set(camera.GetProjection() ==
                                          GfCamera::Orthographic
                                      ? UsdGeomTokens->orthographic
                                      : UsdGeomTokens->perspective);
    to.CreateHorizontalApertureAttr().Set(camera.GetHorizontalAperture());
    to.CreateVerticalApertureAttr().Set(camera.GetVerticalAperture());
    to.CreateHorizontalApertureOffsetAttr().Set(
        camera.GetHorizontalApertureOffset());
    to.CreateVerticalApertureOffsetAttr().Set(
        camera.GetVerticalApertureOffset());
    to.CreateFocalLengthAttr().Set(camera.GetFocalLength());
    to.CreateClippingRangeAttr().Set(
        GfVec2f(camera.GetClippingRange().GetMin(),
                camera.GetClippingRange().GetMax()));
  }

  void addLight(const PhLightComponent3d &from, const SdfPath &path) {
    using Type = PhLightComponent3d::LightType;
    UsdLuxLightAPI light;
    float intensity = from.intensity();
    if (from.lightType() == Type::Directional) {
      const auto distant = UsdLuxDistantLight::Define(_stage, path);
      distant.CreateAngleAttr().Set(0.53f); // the sun's
      light = UsdLuxLightAPI(distant);
    } else if (from.lightType() == Type::Rectangle) {
      const auto rect = UsdLuxRectLight::Define(_stage, path);
      rect.CreateWidthAttr().Set(from.areaWidth());
      rect.CreateHeightAttr().Set(from.areaHeight());
      light = UsdLuxLightAPI(rect);
    } else if (from.lightType() == Type::Disk) {
      const auto disk = UsdLuxDiskLight::Define(_stage, path);
      disk.CreateRadiusAttr().Set(0.5f * from.areaWidth());
      // On a prim of its own, see visit.
      if (isEllipse(&from))
        disk.AddScaleOp().Set(
            GfVec3f(1.0f, from.areaHeight() / from.areaWidth(), 1.0f));
      light = UsdLuxLightAPI(disk);
    } else {
      const auto sphere = UsdLuxSphereLight::Define(_stage, path);
      sphere.CreateRadiusAttr().Set(0.05f);
      sphere.CreateTreatAsPointAttr().Set(true);
      light = UsdLuxLightAPI(sphere);
      // What a ball sends out is over four times what is seen of it.
      intensity *= 4.0f;
      if (from.lightType() == Type::Spot) {
        const auto shaping = UsdLuxShapingAPI::Apply(sphere.GetPrim());
        const float cone = from.spotAngle();
        shaping.CreateShapingConeAngleAttr().Set(cone);
        shaping.CreateShapingConeSoftnessAttr().Set(
            cone > 0.0f
                ? std::clamp(1.0f - from.innerSpotAngle() / cone, 0.0f, 1.0f)
                : 0.0f);
      }
    }
    const bool isFlat =
        from.lightType() == Type::Rectangle || from.lightType() == Type::Disk;
    if (isFlat && from.twoSided())
      ++_leftOut["back of a light that shines from both sides"];
    // The same however large it is.
    light.CreateNormalizeAttr().Set(true);
    light.CreateIntensityAttr().Set(intensity);
    const PhColor color = from.color();
    light.CreateColorAttr().Set(GfVec3f(color.r, color.g, color.b));
    UsdLuxShadowAPI::Apply(light.GetPrim())
        .CreateShadowEnableAttr()
        .Set(from.castShadows());
  }

  struct Written {
    std::shared_ptr<PhMesh3d> mesh;
    std::vector<PhUsdTint> tints;
    bool operator==(const Written &) const = default;
  };
  struct Shared {
    Written of;
    SdfPath path;
  };

  UsdStageRefPtr _stage;
  SdfPath _root;
  std::map<std::string, int> &_leftOut;
  PhUsdMaterialWriter _materials;
  PhUsdPhysicsWriter _physics;
  std::map<std::shared_ptr<PhMesh3d>, int> _uses;
  std::vector<Shared> _written;
  SdfPath _library;
};

} // namespace

void phUsdPlace(const UsdGeomXformable &prim, const PhTransformf &at) {
  Ph3dPose pose;
  pose.position = PhVector3f(phUsdOutOf(at.position()));
  pose.rotation = PhQuaternionf(phUsdOutOf(at.rotation()));
  pose.scale = at.scale();
  place(prim, pose);
}

void phUsdPlace(const UsdGeomXformable &prim, const Eigen::Matrix4f &at) {
  Ph3dPose pose;
  if (ph3dPose(at.cast<double>(), pose)) {
    place(prim, pose);
    return;
  }
  GfMatrix4d matrix;
  for (int row = 0; row < 4; ++row)
    for (int column = 0; column < 4; ++column)
      matrix[row][column] = at(column, row);
  prim.AddTransformOp().Set(matrix);
}

void phUsdWriteFaces(const PhMesh3d &mesh, const UsdGeomMesh &to) {
  std::vector<Part> parts;
  writePoints(mesh, cornersOf(mesh, parts), to);
}

UsdStageRefPtr phUsdWriteStage(const PhNode3d &root,
                               const PhUsdStageWriting &options,
                               std::map<std::string, int> &leftOut) {
  return StageWriter(options, leftOut).write(root);
}
