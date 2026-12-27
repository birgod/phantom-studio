#include "resource/3d/PhMaterial3dResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhCutoutShader.hpp"
#include "render/PhLighting3d.hpp"
#include "render/PhVertexOffset.hpp"
#include "render/PhViewLines.hpp"

float PhMaterialRenderContext::facing() const {
  if (lighting && lighting->isLaidOut)
    return 2.0f;
  return mirrored ? 1.0f : 0.0f;
}

bool PhMaterialRenderContext::spotRows(float (&rows)[4][4]) const {
  const auto lines = phViewLines(viewProjection, cameraPosition);
  if (!lines || viewport.w() <= 0.0f)
    return false;
  constexpr int kRows[] = {0, 1, 3};
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 4; ++column)
      rows[row][column] = viewProjection(kRows[row], column);
  const PhVector3f ahead{Eigen::Vector3f(lines->ahead.cast<float>())};
  rows[3][0] = ahead.x();
  rows[3][1] = ahead.y();
  rows[3][2] = ahead.z();
  rows[3][3] = -ahead.dot(cameraPosition);
  return true;
}

struct PhMaterial3dResource::Impl {
  int renderOrder = 0;
};

PhMaterial3dResource::PhMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}
PhMaterial3dResource::~PhMaterial3dResource() = default;

int PhMaterial3dResource::renderOrder() const { return _impl->renderOrder; }

void PhMaterial3dResource::setRenderOrder(int order) {
  if (_impl->renderOrder == order)
    return;
  _impl->renderOrder = order;
  notifyPropertyChanged("renderOrder");
}

std::unique_ptr<const PhCutoutShader>
PhMaterial3dResource::cutoutShader(double /*time*/) const {
  return nullptr;
}

std::unique_ptr<const PhCutoutShader>
PhMaterial3dResource::shareShader(double /*time*/,
                                  const ShareOf & /*of*/) const {
  return nullptr;
}

std::unique_ptr<const PhVertexOffset>
PhMaterial3dResource::vertexOffset(double /*time*/) const {
  return nullptr;
}

PH_REGISTRATION {
  PhType<PhMaterial3dResource>("Material3dResource")
      .module("Resource")
      .base<PhResource>()
      .property("renderOrder", &PhMaterial3dResource::renderOrder,
                &PhMaterial3dResource::setRenderOrder)
      .meta(PhMeta::Description,
            "Where it draws among the transparent surfaces, which no depth "
            "sorts: lower first, ties as they come.")
      .readOnlyProperty("transparent", &PhMaterial3dResource::isTransparent)
      .typeMeta(PhMeta::Category, "Material")
      .typeMeta(PhMeta::AssetKind, "material")
      .typeMeta(PhMeta::AssetPreview, "material")
      .typeMeta(PhMeta::AssetIcon, "sphere")
      .typeMeta(PhMeta::AssetColor, "#f0a070");
}
