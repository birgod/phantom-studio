#include <asset/PhAssetTypeDesc.hpp>
#include <codec/PhCodecs.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>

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
  EXPECT_EQ(PhAssetTypes::describe("TextureResource").kind, "texture");
  EXPECT_EQ(PhAssetTypes::describe("FontResource").kind, "font");
  EXPECT_EQ(PhAssetTypes::describe("Material3dResource").kind, "material");
  EXPECT_EQ(PhAssetTypes::describe("MovieResource").kind, "media");
  EXPECT_EQ(PhAssetTypes::describe("ScriptResource").kind, "script");
  EXPECT_EQ(PhAssetTypes::describe("Mesh3dResource").kind, "mesh3d");
  EXPECT_EQ(PhAssetTypes::describe("SceneContainer3dResource").kind, "scene3d");
}

TEST(PhAssetTypeDescTest, KindIsInheritedFromTheNearestDeclaringBase) {
  // Both texture subclasses inherit the kind declared on PhTextureResource.
  EXPECT_EQ(PhAssetTypes::describe("ImageTextureResource").kind, "texture");
  EXPECT_EQ(PhAssetTypes::describe("MediaTextureResource").kind, "texture");
  // Scenes all report the kind declared on PhScene.
  EXPECT_EQ(PhAssetTypes::describe("Scene3d").kind, "scene");
  EXPECT_EQ(PhAssetTypes::describe("SceneComposite").kind, "scene");
  EXPECT_EQ(PhAssetTypes::describe("GraphScene").kind, "scene");
}

TEST(PhAssetTypeDescTest, EveryKindOfSceneIsInTheSceneGroup) {
  // The "New Asset" menu groups by this; a scene kind without it fell into
  // "Other" rather than sitting with the rest.
  EXPECT_EQ(PhAssetTypes::describe("Scene3d").group, "Scene");
  EXPECT_EQ(PhAssetTypes::describe("SceneComposite").group, "Scene");
  EXPECT_EQ(PhAssetTypes::describe("GraphScene").group, "Scene");
}

TEST(PhAssetTypeDescTest, PreviewSurfacePrefersTheDerivedDeclaration) {
  // PhImageTextureResource overrides the surface its base declares.
  EXPECT_EQ(PhAssetTypes::describe("TextureResource").preview, "texture");
  EXPECT_EQ(PhAssetTypes::describe("ImageTextureResource").preview, "image");
  EXPECT_EQ(PhAssetTypes::describe("MediaTextureResource").preview, "texture");
  // Every media input inherits the live surface from PhMediaResource; a movie
  // overrides it because it has a poster frame and a playhead to offer. A
  // device with a picture declares the same live surface.
  EXPECT_EQ(PhAssetTypes::describe("MediaResource").preview, "media");
  EXPECT_EQ(PhAssetTypes::describe("WebCameraResource").preview, "media");
  EXPECT_EQ(PhAssetTypes::describe("MovieResource").preview, "video");
  EXPECT_EQ(PhAssetTypes::describe("AudioClipResource").preview, "audio");
  EXPECT_EQ(PhAssetTypes::describe("Mesh3dResource").preview, "mesh");
  EXPECT_EQ(PhAssetTypes::describe("SceneContainer3dResource").preview,
            "scene3d");
}

TEST(PhAssetTypeDescTest, SceneAndContainerFlags) {
  EXPECT_TRUE(PhAssetTypes::describe("Scene3d").isScene);
  EXPECT_TRUE(PhAssetTypes::describe("SceneComposite").isScene);
  EXPECT_TRUE(PhAssetTypes::describe("GraphScene").isScene);
  EXPECT_FALSE(PhAssetTypes::describe("SceneContainer3dResource").isScene);

  // A 3D scene container browses as a folder of published subresources.
  EXPECT_TRUE(PhAssetTypes::describe("SceneContainer3dResource").isContainer);
  EXPECT_FALSE(PhAssetTypes::describe("ImageTextureResource").isContainer);
  EXPECT_TRUE(PhAssetTypes::describe("ImageTextureResource").isResource);
  EXPECT_FALSE(PhAssetTypes::describe("Scene3d").isResource);
}

TEST(PhAssetTypeDescTest, SceneKindDistinguishesSceneTypes) {
  EXPECT_EQ(PhAssetTypes::describe("Scene3d").sceneKind, "3D");
  EXPECT_EQ(PhAssetTypes::describe("SceneComposite").sceneKind, "Composite");
  EXPECT_EQ(PhAssetTypes::describe("GraphScene").sceneKind, "Graph");
  EXPECT_TRUE(PhAssetTypes::describe("ImageTextureResource").sceneKind.empty());
}

TEST(PhAssetTypeDescTest, IconAndColourAreInherited) {
  const PhAssetTypeDesc &texture = PhAssetTypes::describe("TextureResource");
  EXPECT_EQ(texture.icon, "photo");
  EXPECT_EQ(texture.color, "#ce9178");
  // Subclass inherits both.
  EXPECT_EQ(PhAssetTypes::describe("ImageTextureResource").icon, "photo");
  // Scene subclasses declare their own.
  EXPECT_EQ(PhAssetTypes::describe("Scene3d").icon, "cube");
  EXPECT_EQ(PhAssetTypes::describe("SceneComposite").icon, "square");
  EXPECT_EQ(PhAssetTypes::describe("GraphScene").icon, "binary-tree");
}

TEST(PhAssetTypeDescTest, Extensions) {
  const PhAssetTypeDesc &image = PhAssetTypes::describe("ImageTextureResource");
  ASSERT_FALSE(image.extensions.empty());
  EXPECT_EQ(image.extensions.front(), "png");
  // File-backed types come in through import, not the New Asset menu.
  EXPECT_FALSE(image.creatable);
  // ... unless they opt into internal authoring.
  EXPECT_TRUE(PhAssetTypes::describe("ScriptResource").creatable);
}

// An image texture is whatever an image codec reads, and nothing more: a
// format none reads would import as a texture that stays empty.
TEST(PhAssetTypeDescTest, ImageTexturesAreWhatACodecReads) {
  const auto readable = PhCodecExtensions("ImageCodecInterface");
  auto claimed = PhAssetTypes::describe("ImageTextureResource").extensions;
  std::ranges::sort(claimed);
  EXPECT_EQ(claimed, readable);
  for (const std::string &extension : readable)
    EXPECT_EQ(PhAssetTypes::typeForExtension(extension), "ImageTextureResource")
        << extension;
}

TEST(PhAssetTypeDescTest, PreloadOptOutIsHonoured) {
  EXPECT_TRUE(PhAssetTypes::describe("ImageTextureResource").preload);
  EXPECT_FALSE(PhAssetTypes::describe("SceneContainer3dResource").preload);
}

TEST(PhAssetTypeDescTest, DescribeIsCachedAndInvalidatable) {
  const PhAssetTypeDesc *first = &PhAssetTypes::describe("TextureResource");
  EXPECT_EQ(first, &PhAssetTypes::describe("TextureResource"));
  PhAssetTypes::invalidate();
  EXPECT_EQ(PhAssetTypes::describe("TextureResource").kind, "texture");
}

// A .json says nothing of what is in it: one is a sheet's where it lists
// pictures, an animation where it has layers, and no asset's otherwise.
TEST(PhAssetTypeDescTest, AFileOfAnyKindIsATypesOnlyWhenItSaysSo) {
  const std::filesystem::path folder =
      std::filesystem::temp_directory_path() / "ph-asset-type-json";
  std::filesystem::create_directories(folder);
  const auto typeOf = [&](const char *name, const char *text) {
    std::ofstream(folder / name) << text;
    return PhAssetTypes::typeForFile((folder / name).string());
  };
  EXPECT_EQ(
      typeOf("hero.json", R"({"frames": {"a": {"frame": {"x": 0, "y": 0}}}})"),
      "SpriteSheetResource");
  EXPECT_EQ(typeOf("loader.json",
                   R"({"v": "5.7.0", "op": 60, "w": 9, "h": 9, "layers": []})"),
            "LottieResource");
  EXPECT_EQ(typeOf("settings.json", R"({"volume": 1})"), "");
  EXPECT_EQ(PhAssetTypes::typeForExtension("json"), "");
  std::error_code error;
  std::filesystem::remove_all(folder, error);
}
