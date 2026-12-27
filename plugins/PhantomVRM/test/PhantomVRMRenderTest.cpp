#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariantCast.hpp>
#include <scene/3d/components/PhDecalComponent3d.hpp>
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
  std::shared_ptr<PhMaterial3dResource>
  toon(const Texture &map,
       const PhColor &shade = PhColor(0.0f, 0.0f, 0.0f, 1.0f)) const {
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
    set("shadeColor", PhVariant(std::make_shared<PhColor>(shade)));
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

// What is between a light and it keeps the light off, and nothing else does.
TEST_F(PhVrmMToonRender, IsInTheShadowOfWhatIsBeforeALight) {
  const Pose &pose = poses().front();
  const auto look = [&] {
    return seen(plane(false, false, false), toon(nullptr), pose);
  };
  const PhColor lit = look();
  lights[0]->setCastShadows(true);
  EXPECT_LT(apart(look(), lit), 0.012f);

  // On the way from the light, and out of the camera's.
  auto *blocker = add("Blocker");
  blocker->transform().setPosition({1.5f, 1.5f, -1.0f});
  blocker->transform().setScale({0.4f, 0.4f, 0.4f});
  auto resource =
      std::make_shared<PhMesh3dResource>(plane(false, false, false));
  auto shape = std::make_shared<PhMeshComponent3d>();
  shape->setMesh(PhRef<PhMesh3dResource>(resource));
  blocker->addComponent(std::move(shape));
  auto shown = std::make_shared<PhMeshRendererComponent3d>();
  shown->setMaterials({toon(nullptr)});
  blocker->addComponent(std::move(shown));
  const PhColor shadowed = look();
  // As dark as without that light.
  lights[0]->node()->setActive(false);
  const PhColor want = look();
  EXPECT_GT(apart(want, lit), 0.1f);
  EXPECT_LT(apart(shadowed, want), 0.012f)
      << shadowed.r << " and not " << want.r << ", lit " << lit.r;
}

// The first light brings the shade: the first that lights it, not one that is
// for other things.
TEST_F(PhVrmMToonRender, IsShadedByTheFirstLightThatLightsIt) {
  const Pose &pose = poses().front();
  const auto look = [&](const PhColor &shade) {
    return seen(plane(false, false, false), toon(nullptr, shade), pose);
  };
  const PhColor grey(0.4f, 0.4f, 0.4f, 1.0f);
  // Only the light from below is left, which the side that is seen is away
  // from.
  lights[0]->node()->setActive(false);
  const PhColor want = look(grey);
  EXPECT_GT(want.r, look(PhColor(0.0f, 0.0f, 0.0f, 1.0f)).r + 0.05f);

  lights[0]->node()->setActive(true);
  lights[0]->setAffects(2);
  EXPECT_LT(apart(look(grey), want), 0.012f);
}

// A decal is listed with the lights and lights nothing: the one light there is
// then still brings the shade.
TEST_F(PhVrmMToonRender, IsShadedAsBeforeUnderADecal) {
  // Leaning away from the light before the camera, which leaves it shade.
  const Pose pose{"leaning", {0.0f, 0.0f, 60.0f}, {1.0f, 1.0f, 1.0f}};
  for (auto &light : lights)
    light->node()->setActive(false);
  const auto look = [&](const PhColor &shade) {
    return seen(plane(false, false, false), toon(nullptr, shade), pose);
  };
  const PhColor grey(0.4f, 0.4f, 0.4f, 1.0f);
  const PhColor want = look(grey);
  EXPECT_GT(apart(want, look(PhColor(0.0f, 0.0f, 0.0f, 1.0f))), 0.03f)
      << "no shade to be missed";
  auto decal = std::make_shared<PhDecalComponent3d>();
  decal->setSize({20.0f, 20.0f, 20.0f});
  add("Decal")->addComponent(decal);
  EXPECT_LT(apart(look(grey), want), 0.012f);
}

TEST_F(PhVrmMToonRender, IsLitOnTheSideThatIsSeen) {
  expectLitOnTheSideThatIsSeen(
      [this](const Texture &map) { return toon(map); });
}
