#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariantCast.hpp>
#include "PhNormalMapTesting.hpp"

// MToon drawn by the plugin as the engine loads it: its types are the
// plugin's, and reached by their names.
namespace {

class PhVrmMToonRender : public PhNormalMapRender {
protected:
  PhTypeInfo *type = nullptr;

  void SetUp() override {
    PhNormalMapRender::SetUp();
    if (IsSkipped())
      return;
    type = PhTypeRegistry::findType("VrmMToonMaterial3dResource");
    ASSERT_NE(type, nullptr) << "no VRM plugin beside the tests";
  }

  // Its shade goes over into its light all the way.
  std::shared_ptr<PhMaterial3dResource> toon(const Texture &map) const {
    const PhVariant made = type->create();
    const auto [as, owner] =
        PhVariantCast::toObject(made, typeid(PhMaterial3dResource));
    const std::shared_ptr<PhMaterial3dResource> look(
        owner, static_cast<PhMaterial3dResource *>(as));
    if (!look) {
      ADD_FAILURE() << "no MToon material";
      return nullptr;
    }
    const auto set = [&](const char *name, const PhVariant &value) {
      void *object = made.objectRef().get();
      auto *property = type->resolveProperty(name, object, &object);
      EXPECT_TRUE(property && property->setValue(object, value)) << name;
    };
    set("shadingToony", PhVariant(0.0f));
    set("baseColor",
        PhVariant(std::make_shared<PhColor>(0.4f, 0.4f, 0.4f, 1.0f)));
    set("doubleSided", PhVariant(true));
    if (map)
      set("normalMap",
          PhVariant(std::static_pointer_cast<PhTextureResource>(map)));
    return look;
  }
};

} // namespace

TEST_F(PhVrmMToonRender, LeansAsItsVerticesWould) {
  expectLeansAsItsVerticesWould(
      [this](const Texture &map) { return toon(map); });
}

// Mirrored, a plane is the same plane, and its back is its back.
TEST_F(PhVrmMToonRender, AMirroredOneFacesTheSameWay) {
  const auto &all = poses();
  const auto flat = [&](const Pose &pose) {
    return seen(plane(false, false, false), toon(nullptr), pose);
  };
  EXPECT_LT(apart(flat(all[0]), flat(all[1])), 0.012f);
  EXPECT_LT(apart(flat(all[2]), flat(all[3])), 0.012f);
}
