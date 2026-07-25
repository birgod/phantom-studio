#include <PhAssetTypeDesc.hpp>
#include <gtest/gtest.h>

// The descriptor is what the asset browser and property preview read instead of
// branching on type names, so these cases pin the kinds/preview surfaces the UI
// used to derive from its if-else ladders.

TEST(PhAssetTypeDescTest, UnknownTypeIsNotReflected) {
  const PhAssetTypeDesc &desc = PhAssetTypes::describe("NoSuchResource");
  EXPECT_FALSE(desc.reflected);
  EXPECT_FALSE(desc.isScene);
  EXPECT_FALSE(desc.isContainer);
  // Undeclared kinds round-trip the queried name so the browser can still show
  // something for a type it does not know.
  EXPECT_EQ(desc.kind, "NoSuchResource");
  EXPECT_TRUE(desc.preview.empty());
}

TEST(PhAssetTypeDescTest, KindsMatchTheDeclaredMetadata) {
  EXPECT_EQ(PhAssetTypes::describe("PhTextureResource").kind, "texture");
  EXPECT_EQ(PhAssetTypes::describe("PhFontResource").kind, "font");
  EXPECT_EQ(PhAssetTypes::describe("PhMaterial3dResource").kind, "material");
  EXPECT_EQ(PhAssetTypes::describe("PhMediaSourceResource").kind, "media");
  EXPECT_EQ(PhAssetTypes::describe("PhWebCamResource").kind, "media");
  EXPECT_EQ(PhAssetTypes::describe("PhScriptResource").kind, "script");
  EXPECT_EQ(PhAssetTypes::describe("PhMesh3dResource").kind, "mesh3d");
  EXPECT_EQ(PhAssetTypes::describe("PhSceneContainer3dResource").kind,
            "scene3d");
}

TEST(PhAssetTypeDescTest, KindIsInheritedFromTheNearestDeclaringBase) {
  // Both texture subclasses inherit the kind declared on PhTextureResource.
  EXPECT_EQ(PhAssetTypes::describe("PhImageTextureResource").kind, "texture");
  EXPECT_EQ(PhAssetTypes::describe("PhVideoTextureResource").kind, "texture");
  // Scenes all report the kind declared on PhScene.
  EXPECT_EQ(PhAssetTypes::describe("PhScene3d").kind, "scene");
  EXPECT_EQ(PhAssetTypes::describe("PhScene2d").kind, "scene");
  EXPECT_EQ(PhAssetTypes::describe("PhGraphScene").kind, "scene");
}

TEST(PhAssetTypeDescTest, PreviewSurfacePrefersTheDerivedDeclaration) {
  // PhImageTextureResource overrides the surface its base declares.
  EXPECT_EQ(PhAssetTypes::describe("PhTextureResource").preview, "texture");
  EXPECT_EQ(PhAssetTypes::describe("PhImageTextureResource").preview, "image");
  EXPECT_EQ(PhAssetTypes::describe("PhVideoTextureResource").preview,
            "texture");
  EXPECT_EQ(PhAssetTypes::describe("PhMediaSourceResource").preview, "video");
  EXPECT_EQ(PhAssetTypes::describe("PhWebCamResource").preview, "webcam");
  EXPECT_EQ(PhAssetTypes::describe("PhAudioClipResource").preview, "audio");
  EXPECT_EQ(PhAssetTypes::describe("PhMesh3dResource").preview, "mesh");
  EXPECT_EQ(PhAssetTypes::describe("PhSceneContainer3dResource").preview,
            "scene3d");
}

TEST(PhAssetTypeDescTest, SceneAndContainerFlags) {
  EXPECT_TRUE(PhAssetTypes::describe("PhScene3d").isScene);
  EXPECT_TRUE(PhAssetTypes::describe("PhScene2d").isScene);
  EXPECT_TRUE(PhAssetTypes::describe("PhGraphScene").isScene);
  EXPECT_FALSE(PhAssetTypes::describe("PhSceneContainer3dResource").isScene);

  // A 3D scene container browses as a folder of published subresources.
  EXPECT_TRUE(PhAssetTypes::describe("PhSceneContainer3dResource").isContainer);
  EXPECT_FALSE(PhAssetTypes::describe("PhImageTextureResource").isContainer);
  EXPECT_TRUE(PhAssetTypes::describe("PhImageTextureResource").isResource);
  EXPECT_FALSE(PhAssetTypes::describe("PhScene3d").isResource);
}

TEST(PhAssetTypeDescTest, SceneKindDistinguishesSceneTypes) {
  EXPECT_EQ(PhAssetTypes::describe("PhScene3d").sceneKind, "3D");
  EXPECT_EQ(PhAssetTypes::describe("PhScene2d").sceneKind, "2D");
  EXPECT_EQ(PhAssetTypes::describe("PhGraphScene").sceneKind, "Graph");
  EXPECT_TRUE(
      PhAssetTypes::describe("PhImageTextureResource").sceneKind.empty());
}

TEST(PhAssetTypeDescTest, IconAndColourAreInherited) {
  const PhAssetTypeDesc &texture = PhAssetTypes::describe("PhTextureResource");
  EXPECT_EQ(texture.icon, "photo");
  EXPECT_EQ(texture.color, "#ce9178");
  // Subclass inherits both.
  EXPECT_EQ(PhAssetTypes::describe("PhImageTextureResource").icon, "photo");
  // Scene subclasses declare their own.
  EXPECT_EQ(PhAssetTypes::describe("PhScene3d").icon, "cube");
  EXPECT_EQ(PhAssetTypes::describe("PhScene2d").icon, "square");
  EXPECT_EQ(PhAssetTypes::describe("PhGraphScene").icon, "binary-tree");
}

TEST(PhAssetTypeDescTest, Extensions) {
  const PhAssetTypeDesc &image =
      PhAssetTypes::describe("PhImageTextureResource");
  ASSERT_FALSE(image.extensions.empty());
  EXPECT_EQ(image.extensions.front(), "png");
  // File-backed types come in through import, not the New Asset menu.
  EXPECT_FALSE(image.creatable);
  // ... unless they opt into internal authoring.
  EXPECT_TRUE(PhAssetTypes::describe("PhScriptResource").creatable);
}

TEST(PhAssetTypeDescTest, PreloadOptOutIsHonoured) {
  EXPECT_TRUE(PhAssetTypes::describe("PhImageTextureResource").preload);
  EXPECT_FALSE(PhAssetTypes::describe("PhSceneContainer3dResource").preload);
}

TEST(PhAssetTypeDescTest, DescribeIsCachedAndInvalidatable) {
  const PhAssetTypeDesc *first = &PhAssetTypes::describe("PhTextureResource");
  EXPECT_EQ(first, &PhAssetTypes::describe("PhTextureResource"));
  PhAssetTypes::invalidate();
  EXPECT_EQ(PhAssetTypes::describe("PhTextureResource").kind, "texture");
}
