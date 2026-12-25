#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include "PhNormalMapTesting.hpp"

namespace {

std::shared_ptr<PhMaterial3dResource>
pbr(const std::shared_ptr<PhImageTextureResource> &map) {
  auto look = std::make_shared<PhPbrMaterial3dResource>();
  look->setBaseColor(PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  look->setNormalMap(PhRef<PhTextureResource>(map));
  return look;
}

std::shared_ptr<PhMaterial3dResource>
lit(const std::shared_ptr<PhImageTextureResource> &map) {
  auto look = std::make_shared<PhLitMaterial3dResource>();
  look->setBaseColor(PhColor(0.3f, 0.3f, 0.3f, 1.0f));
  look->setNormalMap(PhRef<PhTextureResource>(map));
  return look;
}

} // namespace

TEST_F(PhNormalMapRender, PbrLeansAsItsVerticesWould) {
  expectLeansAsItsVerticesWould(pbr);
}
TEST_F(PhNormalMapRender, LitLeansAsItsVerticesWould) {
  expectLeansAsItsVerticesWould(lit);
}

TEST_F(PhNormalMapRender, PbrIsLitOnTheSideThatIsSeen) {
  expectLitOnTheSideThatIsSeen(pbr);
}
TEST_F(PhNormalMapRender, LitIsLitOnTheSideThatIsSeen) {
  expectLitOnTheSideThatIsSeen(lit);
}
