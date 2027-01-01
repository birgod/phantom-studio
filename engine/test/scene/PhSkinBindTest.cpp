#include <command/component/PhBindSkinCommand.hpp>
#include <core/PhMeshModify.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhSkin3dResource.hpp>
#include <scene/3d/PhFigureBodies3d.hpp>
#include <scene/3d/PhHumanoid3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhSkinComponent3d.hpp>

#include <chrono>
#include <memory>
#include <numbers>
#include <string>
#include <thread>

#include <gtest/gtest.h>

// A mesh that came without a skin follows bones that were laid into it.
namespace {

using Vec3 = Eigen::Vector3f;

// A post of 2 m and a row of two bones in it, under an armature that is no
// bone. All of it somewhere, and the mesh a hundred times as large in its own
// space.
struct Post {
  PhScene3d scene;
  PhNode3d *model = scene.rootNode()->createChild("Model");
  PhNode3d *flesh = model->createChild("Flesh");
  PhNode3d *rig = model->createChild("Rig");
  PhNode3d *armature = rig->createChild("Armature");
  PhNode3d *lower = armature->createChild("Lower");
  PhNode3d *upper = lower->createChild("Upper");
  std::shared_ptr<PhSkinComponent3d> skin =
      std::make_shared<PhSkinComponent3d>();

  Post() {
    model->transform().setPosition({3, 0, 1});
    flesh->transform().setPosition({0, 1, 0});
    flesh->transform().setScale({0.01f, 0.01f, 0.01f});
    lower->transform().setPosition({0, 0.02f, 0});
    upper->transform().setPosition({0, 1, 0});
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(
        std::make_shared<PhMesh3dResource>(PhMeshModify::subdivide(
            PhPrimitiveMesh3d::makeBoxGeometry(20, 200, 20), 4, false))));
    flesh->addComponent(mesh);
    flesh->addComponent(skin);
    skin->setGpu(false);
  }
  bool settle() {
    for (int i = 0; i < 2000; ++i) {
      scene.advanceContent(0.0);
      if (skin->skinnedMesh())
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
  }
  // The middle of the top, in the world.
  Vec3 top() const {
    Vec3 sum = Vec3::Zero();
    int count = 0;
    const auto bent = skin->skinnedMesh()->mesh();
    const auto rest = flesh->getComponent<PhMeshComponent3d>()->mesh()->mesh();
    const Eigen::Affine3f at(flesh->worldMatrix().toEigen());
    for (uint32_t i = 0; i < rest->vertexCount(); ++i)
      if (rest->vertices()[i].position.y() > 99.0f) {
        sum += at * bent->vertices()[i].position.toEigen();
        ++count;
      }
    return sum / static_cast<float>(count);
  }
};

} // namespace

TEST(PhSkinBind, TheMeshFollowsTheBonesLaidIntoIt) {
  Post post;
  EXPECT_FALSE(post.skin->bind()) << "no skeleton is chosen";
  post.skin->setSkeleton(PhRef<PhNode3d>(post.rig));
  ASSERT_TRUE(post.skin->bind());
  EXPECT_EQ(
      post.skin->boundJoints(),
      (std::vector<std::string>{"Armature/Lower", "Armature/Lower/Upper"}));
  ASSERT_TRUE(post.settle()) << post.skin->status().message;
  EXPECT_LT((post.top() - Vec3(3, 2, 1)).norm(), 1e-3f);

  // Bent by a quarter to the side in the middle.
  post.upper->transform().setRotation(PhQuaternionf(Eigen::Quaternionf(
      Eigen::AngleAxisf(-std::numbers::pi_v<float> / 2, Vec3::UnitZ()))));
  ASSERT_TRUE(post.settle());
  EXPECT_LT((post.top() - Vec3(3.98f, 1.02f, 1)).norm(), 0.02f);
  ASSERT_TRUE(post.skin->restMesh());
  EXPECT_TRUE(post.skin->restMesh()->isSkinned());

  // Bound anew, as they are now.
  ASSERT_TRUE(post.skin->bind());
  ASSERT_TRUE(post.settle());
  EXPECT_LT((post.top() - Vec3(3, 2, 1)).norm(), 1e-3f);

  post.skin->unbind();
  post.scene.advanceContent(0.0);
  EXPECT_FALSE(post.skin->skinnedMesh());
  EXPECT_FALSE(post.skin->isBound());
}

TEST(PhSkinBind, IsSaved) {
  Post post;
  post.skin->setSkeleton(PhRef<PhNode3d>(post.rig));
  ASSERT_TRUE(post.skin->bind());
  post.upper->transform().setRotation(PhQuaternionf(Eigen::Quaternionf(
      Eigen::AngleAxisf(-std::numbers::pi_v<float> / 2, Vec3::UnitZ()))));
  ASSERT_TRUE(post.settle());
  const PhArchive saved = PhScene3dArchive::saveComponent(*post.skin);
  auto again = std::dynamic_pointer_cast<PhSkinComponent3d>(
      std::shared_ptr<PhComponent3d>(
          PhScene3dArchive::instantiateComponent(saved)));
  ASSERT_TRUE(again);
  EXPECT_EQ(again->boundJoints(), post.skin->boundJoints());
  EXPECT_EQ(again->boundAt(), post.skin->boundAt());
  post.flesh->removeComponent(post.skin.get());
  post.skin = again;
  again->setSkeleton(PhRef<PhNode3d>(post.rig));
  post.flesh->addComponent(again);
  ASSERT_TRUE(post.settle()) << again->status().message;
  EXPECT_LT((post.top() - Vec3(3.98f, 1.02f, 1)).norm(), 0.02f);
}

// A second mesh, a coat, is bound to the bones that the body of the model
// follows, and not to what else is under it.
TEST(PhSkinBind, TakesTheBonesOfASkin) {
  Post post;
  post.rig->createChild("Lamp");
  auto body = std::make_shared<PhSkinComponent3d>();
  auto joints = std::make_shared<PhSkin3dResource>();
  joints->setJoints({{"Armature/Lower/Upper", PhMatrix4f::Identity()}});
  body->setSkin(PhRef<PhSkin3dResource>(joints));
  body->setSkeleton(PhRef<PhNode3d>(post.rig));
  post.rig->createChild("Body")->addComponent(body);
  post.skin->setSkeleton(PhRef<PhNode3d>(post.rig));
  ASSERT_TRUE(post.skin->bind());
  EXPECT_EQ(post.skin->boundJoints(),
            (std::vector<std::string>{"Armature/Lower/Upper"}));
}

// What falls of a figure whose mesh was bound here is by its bones.
TEST(PhSkinBind, AFigureHasItsBodiesFromIt) {
  Post post;
  post.skin->setSkeleton(PhRef<PhNode3d>(post.rig));
  const uint64_t before = phFigureKeyOf(*post.model);
  ASSERT_TRUE(post.skin->bind());
  ASSERT_TRUE(post.settle());
  EXPECT_NE(phFigureKeyOf(*post.model), before);
  PhHumanoidMap3d map;
  const PhFigureBodies3d figure = phFigureBodiesOf(*post.model, map);
  ASSERT_EQ(figure.bodies.size(), 2u);
  for (const PhFigureBody3d &body : figure.bodies) {
    EXPECT_TRUE(body.node == post.lower || body.node == post.upper);
    EXPECT_NEAR(body.radius, 0.12f, 0.03f);
  }
}

TEST(PhSkinBind, IsOneStepToUndo) {
  Post post;
  PhBindSkinCommand bind(post.skin.get());
  EXPECT_NE(bind.whyNot(), "");
  post.skin->setSkeleton(PhRef<PhNode3d>(post.rig));
  EXPECT_EQ(bind.whyNot(), "");
  EXPECT_NE(PhUnbindSkinCommand(post.skin.get()).whyNot(), "");
  bind.execute();
  const std::vector<float> at = post.skin->boundAt();
  ASSERT_TRUE(post.skin->isBound());
  bind.undo();
  EXPECT_FALSE(post.skin->isBound());
  post.upper->transform().setPosition({0, 2, 0});
  bind.execute();
  EXPECT_EQ(post.skin->boundAt(), at) << "as it was, not as it would be now";
  PhUnbindSkinCommand unbind(post.skin.get());
  unbind.execute();
  EXPECT_FALSE(post.skin->isBound());
  unbind.undo();
  EXPECT_EQ(post.skin->boundAt(), at);
}
