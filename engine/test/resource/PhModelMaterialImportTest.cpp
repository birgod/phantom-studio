#include <PhEngine.hpp>
#include <codec/3d/Ph3dCodec.hpp>
#include <codec/PhCodecRegistry.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhTextureResource.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>

// What a model file says about its materials, and what arrives.
//
// The decode result is the whole contract between a format and the engine's
// material system: whatever a codec does not put here is lost, silently and
// without anything looking broken. These tests are written against the
// description rather than against pixels for that reason -- the question is
// whether the parameter survived the boundary, not how it shades once it has.
namespace {

namespace fs = std::filesystem;

class ModelFixture {
public:
  ModelFixture()
      : _dir(fs::temp_directory_path() /
             ("ph-model-import-" +
              std::to_string(std::chrono::steady_clock::now()
                                 .time_since_epoch()
                                 .count()))) {
    fs::create_directories(_dir);
  }
  ~ModelFixture() {
    std::error_code ec;
    fs::remove_all(_dir, ec);
  }

  ModelFixture(const ModelFixture &) = delete;
  ModelFixture &operator=(const ModelFixture &) = delete;

  std::string write(const std::string &name, const std::string &contents) {
    const fs::path path = _dir / name;
    std::ofstream out(path, std::ios::binary);
    out << contents;
    out.close();
    return path.string();
  }

  // A real image file, so the texture path is exercised the way a model's own
  // texture would be rather than through a hand-made byte array.
  std::string writePng(const std::string &name) {
    auto image = PhImage::createSolid(2, 2, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
    const fs::path path = _dir / name;
    if (!image || !PhWriteImage(path.string(), *image))
      return {};
    return path.string();
  }

  const fs::path &dir() const { return _dir; }

private:
  fs::path _dir;
};

bool decode(const std::string &path, const char *ext, Ph3dDecodeResult &out) {
  auto *codec = Ph3dCodecForExtension(ext);
  if (!codec)
    return false;
  return codec->decode(path, out);
}

// A glTF with one triangle and whatever materials the caller writes. Small
// enough to read, complete enough for tinygltf to accept.
std::string gltfWithMaterials(const std::string &materialsJson,
                              const std::string &extraTopLevel = {}) {
  return R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
  "accessors": [{
    "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
    "min": [0,0,0], "max": [1,1,0]
  }],
  "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}],
  "buffers": [{
    "byteLength": 36,
    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"
  }],
  "materials": )" +
         materialsJson + extraTopLevel + "\n}\n";
}

} // namespace

// Every parameter glTF states has somewhere to land. Before this, a file could
// say "metal, rough 0.9, emissive" and arrive as the default dielectric with
// nothing reporting a loss.
TEST(PhModelMaterialImport, GltfPbrParametersReachTheDescription) {
  ModelFixture fixture;
  const std::string path =
      fixture.write("material.gltf", gltfWithMaterials(R"([{
    "name": "Brass",
    "pbrMetallicRoughness": {
      "baseColorFactor": [0.8, 0.6, 0.2, 1.0],
      "metallicFactor": 1.0,
      "roughnessFactor": 0.35
    },
    "emissiveFactor": [0.1, 0.2, 0.3],
    "doubleSided": true,
    "alphaMode": "BLEND",
    "extensions": {
      "KHR_materials_ior": {"ior": 1.8},
      "KHR_materials_clearcoat": {
        "clearcoatFactor": 0.5, "clearcoatRoughnessFactor": 0.2
      },
      "KHR_materials_emissive_strength": {"emissiveStrength": 4.0}
    }
  }])"));

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.materials.size(), 1u);
  const auto &material = result.materials[0];

  EXPECT_EQ(material.name, "Brass");
  EXPECT_FLOAT_EQ(material.baseColor.r, 0.8f);
  EXPECT_FLOAT_EQ(material.baseMetalness, 1.0f)
      << "a fully metallic material arrived as a dielectric";
  EXPECT_FLOAT_EQ(material.specularRoughness, 0.35f);
  EXPECT_FLOAT_EQ(material.emissionColor.g, 0.2f);
  EXPECT_FLOAT_EQ(material.emissionLuminance, 4.0f);
  EXPECT_FLOAT_EQ(material.specularIor, 1.8f);
  EXPECT_FLOAT_EQ(material.coatWeight, 0.5f);
  EXPECT_FLOAT_EQ(material.coatRoughness, 0.2f);
  EXPECT_TRUE(material.doubleSided);
  EXPECT_TRUE(material.transparent);
}

// The colour of a glTF's sheen is a weight and a colour here, and its
// anisotropy widens the roughness one way where OpenPBR's keeps the two of a
// size.
TEST(PhModelMaterialImport, GltfSheenAndAnisotropyReachTheDescription) {
  ModelFixture fixture;
  const std::string path = fixture.write("cloth.gltf", gltfWithMaterials(R"([{
    "name": "Velvet",
    "extensions": {
      "KHR_materials_sheen": {
        "sheenColorFactor": [0.8, 0.4, 0], "sheenRoughnessFactor": 0.6
      }
    }
  }, {
    "name": "Brushed",
    "pbrMetallicRoughness": {"roughnessFactor": 0.4},
    "extensions": {
      "KHR_materials_anisotropy": {
        "anisotropyStrength": 0.5, "anisotropyRotation": 1.5707963
      }
    }
  }, {"name": "Plain"}])"));

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.materials.size(), 3u);
  const auto &velvet = result.materials[0];
  EXPECT_FLOAT_EQ(velvet.fuzzWeight, 0.8f);
  EXPECT_FLOAT_EQ(velvet.fuzzColor.r, 1.0f);
  EXPECT_FLOAT_EQ(velvet.fuzzColor.g, 0.5f);
  EXPECT_FLOAT_EQ(velvet.fuzzColor.b, 0.0f);
  EXPECT_FLOAT_EQ(velvet.fuzzRoughness, 0.6f);
  EXPECT_FLOAT_EQ(velvet.specularRoughnessAnisotropy, 0.0f);

  const auto &brushed = result.materials[1];
  // The squares of its roughnesses: 0.16 and a quarter of the way on to 1.
  const float across = 0.16f;
  const float along = 0.16f + 0.84f * 0.25f;
  const float less = 1.0f - brushed.specularRoughnessAnisotropy;
  const float square = brushed.specularRoughness * brushed.specularRoughness;
  EXPECT_NEAR(less, across / along, 1e-4f);
  EXPECT_NEAR(square * std::sqrt(2.0f / (1.0f + less * less)), along, 1e-4f);
  EXPECT_NEAR(brushed.geometryTangentRotation, 90.0f, 1e-3f);
  EXPECT_FLOAT_EQ(brushed.fuzzWeight, 0.0f);

  const auto &plain = result.materials[2];
  EXPECT_FLOAT_EQ(plain.fuzzWeight, 0.0f);
  EXPECT_FLOAT_EQ(plain.specularRoughnessAnisotropy, 0.0f);
}

// A material that emits nothing must not be given a luminance. The strength
// extension is a multiplier, so defaulting it to 1 for every material would
// make the black emissive factor of an ordinary material meaningful.
TEST(PhModelMaterialImport, GltfMaterialWithoutEmissionStaysUnlit) {
  ModelFixture fixture;
  const std::string path =
      fixture.write("plain.gltf", gltfWithMaterials(R"([{"name": "Plain"}])"));

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.materials.size(), 1u);
  EXPECT_FLOAT_EQ(result.materials[0].emissionLuminance, 0.0f);
}

// One image referenced by two materials is one texture. It used to be copied
// per primitive, so a model with a shared atlas carried as many decoded copies
// of it as it had pieces.
TEST(PhModelMaterialImport, GltfSharesOneTextureBetweenMaterials) {
  ModelFixture fixture;
  const std::string png = fixture.writePng("albedo.png");
  if (png.empty())
    GTEST_SKIP() << "no PNG encoder available";

  const std::string path = fixture.write("shared.gltf", gltfWithMaterials(
                                                            R"([
    {"name": "A", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}},
    {"name": "B", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}
  ])",
                                                            R"(,
  "textures": [{"source": 0}],
  "images": [{"uri": "albedo.png"}])"));

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.materials.size(), 2u);
  EXPECT_EQ(result.textures.size(), 1u)
      << "the shared image was decoded once per material";
  EXPECT_EQ(result.materials[0].baseColorMap, 0);
  EXPECT_EQ(result.materials[1].baseColorMap, 0)
      << "the second material points at a different copy of the same image";
}

// The sampler is the texture's, so one image under two samplers arrives as two
// textures, each sampled the way the file says. A texture with no sampler is
// glTF's default: repeat, linear.
TEST(PhModelMaterialImport, GltfSamplersReachTheTextures) {
  ModelFixture fixture;
  const std::string png = fixture.writePng("label.png");
  if (png.empty())
    GTEST_SKIP() << "no PNG encoder available";

  const std::string path = fixture.write("sampled.gltf", gltfWithMaterials(
                                                             R"([
    {"name": "Label", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}},
     "emissiveTexture": {"index": 1}}
  ])",
                                                             R"(,
  "samplers": [{"wrapS": 33071, "wrapT": 33648, "magFilter": 9728,
                "minFilter": 9986}],
  "textures": [{"source": 0, "sampler": 0}, {"source": 0}],
  "images": [{"uri": "label.png"}])"));

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.textures.size(), 2u);

  const auto &sampled = result.textures[result.materials[0].baseColorMap];
  EXPECT_EQ(sampled.wrapU, PhTextureWrap::ClampToEdge);
  EXPECT_EQ(sampled.wrapV, PhTextureWrap::MirroredRepeat);
  EXPECT_EQ(sampled.magFilter, PhTextureFilter::Nearest);
  EXPECT_EQ(sampled.minFilter, PhTextureFilter::Nearest);

  const auto &plain = result.textures[result.materials[0].emissionColorMap];
  EXPECT_EQ(plain.wrapU, PhTextureWrap::Repeat);
  EXPECT_EQ(plain.wrapV, PhTextureWrap::Repeat);
  EXPECT_EQ(plain.magFilter, PhTextureFilter::Linear);

  // And the texture the model publishes is sampled that way.
  PhSceneContainer3dResource model;
  ASSERT_TRUE(model.loadSource(path));
  auto texture = model.findTexture(
      "textures/" + std::to_string(result.materials[0].baseColorMap));
  ASSERT_TRUE(texture);
  EXPECT_EQ(texture->wrapU(), PhTextureWrap::ClampToEdge);
  EXPECT_EQ(texture->wrapV(), PhTextureWrap::MirroredRepeat);
  EXPECT_EQ(texture->magFilter(), PhTextureFilter::Nearest);
}

// The shader multiplies vertex colour by the material's base colour. Seeding
// the vertices with the base colour factor therefore applied it twice: a 0.5
// material rendered at 0.25, which reads as "the importer is a bit dark"
// rather than as a bug.
TEST(PhModelMaterialImport, GltfVerticesAreWhiteWhenTheFileHasNoColours) {
  ModelFixture fixture;
  const std::string path = fixture.write("grey.gltf", gltfWithMaterials(R"([{
    "name": "Grey",
    "pbrMetallicRoughness": {"baseColorFactor": [0.5, 0.5, 0.5, 1.0]}
  }])"));

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.primitives.size(), 1u);
  ASSERT_FALSE(result.primitives[0].mesh.vertices.empty());
  for (const auto &vertex : result.primitives[0].mesh.vertices) {
    EXPECT_FLOAT_EQ(vertex.color.r, 1.0f)
        << "the base colour factor was baked into the vertices as well as the "
           "material, so it gets applied twice";
    EXPECT_FLOAT_EQ(vertex.color.g, 1.0f);
    EXPECT_FLOAT_EQ(vertex.color.b, 1.0f);
  }
  EXPECT_FLOAT_EQ(result.materials[0].baseColor.r, 0.5f)
      << "the factor belongs on the material";
}

// A primitive names a material rather than owning one, so two primitives using
// one material are two references to a single description.
TEST(PhModelMaterialImport, GltfPrimitivesNameSharedMaterials) {
  ModelFixture fixture;
  const std::string path =
      fixture.write("named.gltf", gltfWithMaterials(R"([{"name": "Only"}])"));

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.primitives.size(), 1u);
  EXPECT_EQ(result.primitives[0].material, 0);
}

// ufbx normalises OBJ's material statements onto the same PBR set it gives
// FBX, so the OBJ path exercises the same translation with a fixture that can
// be read in the test.
TEST(PhModelMaterialImport, ObjSplitsAMeshByMaterial) {
  ModelFixture fixture;
  fixture.write("two.mtl", R"(newmtl Red
Kd 1.0 0.0 0.0

newmtl Green
Kd 0.0 1.0 0.0
)");
  const std::string path = fixture.write("two.obj", R"(mtllib two.mtl
v 0 0 0
v 1 0 0
v 1 1 0
v 0 1 0
v 2 0 0
v 3 0 0
v 3 1 0
usemtl Red
f 1 2 3
f 1 3 4
usemtl Green
f 5 6 7
)");

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "obj", result));

  // Two materials in the file, two things to draw. Taking only the first
  // painted the whole mesh in it.
  ASSERT_EQ(result.materials.size(), 2u);
  ASSERT_EQ(result.primitives.size(), 2u)
      << "the mesh was not split by material";
  EXPECT_NE(result.primitives[0].material, result.primitives[1].material)
      << "both halves ended up on one material";

  // And the values came across, not just the names.
  const auto &first = result.materials[result.primitives[0].material];
  const auto &second = result.materials[result.primitives[1].material];
  EXPECT_GT(first.baseColor.r + second.baseColor.r, 0.9f);
  EXPECT_GT(first.baseColor.g + second.baseColor.g, 0.9f);
  EXPECT_NE(first.baseColor.r > 0.5f, second.baseColor.r > 0.5f)
      << "both materials came back the same colour";
}

// A model's parts let go while nothing uses them are read back from its file
// when one is wanted -- once for all of them, so its siblings come back too --
// and an edit to its material, which is not read back, stays.
TEST(PhModelMaterialImport, PartsLetGoAreReadBackFromTheModelTogether) {
  ModelFixture fixture;
  const std::string png = fixture.writePng("label.png");
  if (png.empty())
    GTEST_SKIP() << "no PNG encoder available";
  const std::string path = fixture.write("released.gltf", gltfWithMaterials(R"([
    {"name": "Label", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}
  ])",
                                                                            R"(,
  "textures": [{"source": 0}],
  "images": [{"uri": "label.png"}])"));

  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize());
  auto &resources = engine.getSubsystem<PhResourceServer>();
  auto model = std::static_pointer_cast<PhSceneContainer3dResource>(
      resources.createInternal("released-model", [&path] {
        auto made = std::make_shared<PhSceneContainer3dResource>();
        made->loadSource(path);
        return made;
      }));
  ASSERT_TRUE(model);
  model->publishInto(resources);
  ASSERT_TRUE(resources.waitForLoads(std::chrono::seconds(10)));
  auto mesh = std::dynamic_pointer_cast<PhMesh3dResource>(
      resources.findById("released-model#mesh:meshes/0"));
  auto texture = std::dynamic_pointer_cast<PhImageTextureResource>(
      resources.findById("released-model#tex:textures/0"));
  auto material = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      resources.findById("released-model#mat:materials/0"));
  ASSERT_TRUE(mesh && texture && material);
  const PhColor edited(0.0f, 1.0f, 0.0f, 1.0f);
  material->setBaseColor(edited);

  EXPECT_GT(mesh->contentBytes(), 0u);
  EXPECT_GT(texture->contentBytes(), 0u);
  EXPECT_TRUE(mesh->releaseIfUnused());
  EXPECT_TRUE(texture->releaseIfUnused());
  EXPECT_EQ(mesh->vertexCount(), 0u);
  EXPECT_EQ(texture->image(), nullptr);

  mesh->load();
  EXPECT_EQ(mesh->vertexCount(), 3u);
  EXPECT_NE(texture->image(), nullptr) << "read back with its sibling";
  EXPECT_EQ(material->baseColor(), edited);

  // Content handed over in code is the mesh's own: nothing reads it back.
  mesh->setMesh(std::make_shared<PhMesh3d>());
  EXPECT_FALSE(mesh->canReleaseContent());
  engine.finalize();
}
