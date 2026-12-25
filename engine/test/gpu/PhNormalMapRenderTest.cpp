#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include "PhNormalMapTesting.hpp"

TEST_F(PhNormalMapRender, PbrLeansAsItsVerticesWould) {
  expectLeansAsItsVerticesWould([](const Texture &map) {
    auto look = std::make_shared<PhPbrMaterial3dResource>();
    look->setBaseColor(PhColor(0.5f, 0.5f, 0.5f, 1.0f));
    look->setNormalMap(PhRef<PhTextureResource>(map));
    return look;
  });
}

TEST_F(PhNormalMapRender, LitLeansAsItsVerticesWould) {
  expectLeansAsItsVerticesWould([](const Texture &map) {
    auto look = std::make_shared<PhLitMaterial3dResource>();
    look->setBaseColor(PhColor(0.3f, 0.3f, 0.3f, 1.0f));
    look->setNormalMap(PhRef<PhTextureResource>(map));
    return look;
  });
}
