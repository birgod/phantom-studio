#include <PhEngine.hpp>
#include <codec/3d/Ph3dCodec.hpp>
#include <codec/PhCodecRegistry.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhUvPlacement.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhTextureResource.hpp>
#include <serialization/PhSerializer.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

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
  std::string writePng(const std::string &name,
                       const PhColor &color = {1.0f, 0.0f, 0.0f, 1.0f}) {
    auto image = PhImage::createSolid(2, 2, color);
    const fs::path path = _dir / name;
    if (!image || !PhWriteImage(path.string(), *image))
      return {};
    return path.string();
  }

  // One of a single channel.
  std::string writeGreyPng(const std::string &name, uint8_t grey) {
    const PhImage image(PhByteArray(&grey, 1), 1, 1, PhPixelFormat::R8);
    const fs::path path = _dir / name;
    return PhWriteImage(path.string(), image) ? path.string() : std::string();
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

// In nanometres there. Where only a picture says how thick it is it is as thick
// as that is on the whole, and where one says where it is there is none.
TEST(PhModelMaterialImport, GltfIridescenceIsAThinFilm) {
  ModelFixture fixture;
  const std::string path = fixture.write("film.gltf", gltfWithMaterials(R"([{
    "extensions": {"KHR_materials_iridescence": {
      "iridescenceFactor": 0.75, "iridescenceIor": 1.6,
      "iridescenceThicknessMaximum": 550
    }}
  }, {
    "extensions": {"KHR_materials_iridescence": {
      "iridescenceFactor": 1, "iridescenceThicknessTexture": {"index": 0}
    }}
  }, {
    "extensions": {"KHR_materials_iridescence": {
      "iridescenceFactor": 1, "iridescenceTexture": {"index": 0}
    }}
  }, {}])",
                                                                        R"(,
  "textures": [{"source": 0}],
  "images": [{"uri": "film.png"}])"));
  fixture.writePng("film.png");
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.materials.size(), 4u);
  EXPECT_FLOAT_EQ(result.materials[0].thinFilmWeight, 0.75f);
  EXPECT_FLOAT_EQ(result.materials[0].thinFilmThickness, 0.55f);
  EXPECT_FLOAT_EQ(result.materials[0].thinFilmIor, 1.6f);
  EXPECT_FLOAT_EQ(result.materials[1].thinFilmWeight, 1.0f);
  EXPECT_FLOAT_EQ(result.materials[1].thinFilmThickness, 0.25f);
  EXPECT_FLOAT_EQ(result.materials[1].thinFilmIor, 1.3f);
  EXPECT_FLOAT_EQ(result.materials[2].thinFilmWeight, 0.0f);
  EXPECT_FLOAT_EQ(result.materials[3].thinFilmWeight, 0.0f);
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

// Glass is seen through, and what is inside it takes light as it goes. Without
// a volume it is a pane.
TEST(PhModelMaterialImport, GltfTransmissionReachesTheDescription) {
  ModelFixture fixture;
  const std::string path = fixture.write("glass.gltf", gltfWithMaterials(R"([{
    "name": "Bottle",
    "pbrMetallicRoughness": {"metallicFactor": 0, "roughnessFactor": 0},
    "extensions": {
      "KHR_materials_transmission": {"transmissionFactor": 0.9},
      "KHR_materials_volume": {
        "thicknessFactor": 0.4, "attenuationDistance": 0.2,
        "attenuationColor": [0.1, 0.6, 0.3]
      }
    }
  }, {
    "name": "Window",
    "pbrMetallicRoughness": {"baseColorFactor": [0.9, 0.8, 0.7, 1]},
    "extensions": {"KHR_materials_transmission": {"transmissionFactor": 1}}
  }, {"name": "Wall"}])"));

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.materials.size(), 3u);
  const auto &bottle = result.materials[0];
  EXPECT_FLOAT_EQ(bottle.transmissionWeight, 0.9f);
  EXPECT_FLOAT_EQ(bottle.geometryThickness, 0.4f);
  EXPECT_FLOAT_EQ(bottle.transmissionDepth, 0.2f);
  EXPECT_FLOAT_EQ(bottle.transmissionColor.g, 0.6f);

  const auto &window = result.materials[1];
  EXPECT_FLOAT_EQ(window.transmissionWeight, 1.0f);
  EXPECT_FLOAT_EQ(window.geometryThickness, 0.0f);
  EXPECT_FLOAT_EQ(window.transmissionDepth, 0.0f);
  EXPECT_FLOAT_EQ(window.transmissionColor.g, 0.8f);

  EXPECT_FLOAT_EQ(result.materials[2].transmissionWeight, 0.0f);
}

// What is no metal mirrors as strongly as told, and in its colour; a metal as
// it did.
TEST(PhModelMaterialImport, GltfSpecularIsOfWhatIsNoMetal) {
  ModelFixture fixture;
  const std::string path =
      fixture.write("specular.gltf", gltfWithMaterials(R"([{
    "pbrMetallicRoughness": {"metallicFactor": 0},
    "extensions": {"KHR_materials_specular": {
      "specularFactor": 0.25, "specularColorFactor": [1, 0.5, 0.2]}}
  }, {
    "pbrMetallicRoughness": {"metallicFactor": 1},
    "extensions": {"KHR_materials_specular": {
      "specularFactor": 0.25, "specularColorFactor": [1, 0.5, 0.2]}}
  }, {"pbrMetallicRoughness": {"metallicFactor": 0}}])"));
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.materials.size(), 3u);
  EXPECT_FLOAT_EQ(result.materials[0].specularWeight, 0.25f);
  EXPECT_FLOAT_EQ(result.materials[0].specularColor.g, 0.5f);
  EXPECT_FLOAT_EQ(result.materials[1].specularWeight, 1.0f);
  EXPECT_FLOAT_EQ(result.materials[1].specularColor.g, 1.0f);
  EXPECT_FLOAT_EQ(result.materials[2].specularWeight, 1.0f);
}

// Twenty over the Abbe number, and past 1 a number below any glass's.
TEST(PhModelMaterialImport, GltfDispersionIsTheAbbeNumbers) {
  ModelFixture fixture;
  const std::string path = fixture.write("prism.gltf", gltfWithMaterials(R"([
    {"extensions": {"KHR_materials_dispersion": {"dispersion": 0.4}}},
    {"extensions": {"KHR_materials_dispersion": {"dispersion": 4}}},
    {}])"));
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.materials.size(), 3u);
  const auto parted = [&](size_t i) {
    return 20.0f * result.materials[i].transmissionDispersionScale /
           result.materials[i].transmissionDispersionAbbeNumber;
  };
  EXPECT_FLOAT_EQ(parted(0), 0.4f);
  EXPECT_FLOAT_EQ(parted(1), 4.0f);
  EXPECT_LE(result.materials[1].transmissionDispersionScale, 1.0f);
  EXPECT_EQ(result.materials[2].transmissionDispersionScale, 0.0f);
}

// A leaf lets light through without an inside, wax with one.
TEST(PhModelMaterialImport, GltfDiffuseTransmissionReachesTheDescription) {
  ModelFixture fixture;
  const std::string path = fixture.write("leaf.gltf", gltfWithMaterials(R"([{
    "extensions": {"KHR_materials_diffuse_transmission": {
      "diffuseTransmissionFactor": 0.6,
      "diffuseTransmissionColorFactor": [0.2, 0.9, 0.1]}}
  }, {
    "extensions": {
      "KHR_materials_diffuse_transmission": {"diffuseTransmissionFactor": 1},
      "KHR_materials_volume": {
        "thicknessFactor": 0.3, "attenuationDistance": 0.02}}
  }, {}])"));
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.materials.size(), 3u);
  const auto &leaf = result.materials[0];
  EXPECT_TRUE(leaf.geometryThinWalled);
  EXPECT_FLOAT_EQ(leaf.subsurfaceWeight, 0.6f);
  EXPECT_FLOAT_EQ(leaf.subsurfaceColor.g, 0.9f);
  EXPECT_FLOAT_EQ(leaf.subsurfaceScatterAnisotropy, 1.0f);
  const auto &wax = result.materials[1];
  EXPECT_FALSE(wax.geometryThinWalled);
  EXPECT_FLOAT_EQ(wax.subsurfaceTranslucency, 1.0f);
  EXPECT_FLOAT_EQ(wax.subsurfaceRadius, 0.02f);
  EXPECT_FLOAT_EQ(wax.geometryThickness, 0.3f);
  EXPECT_FLOAT_EQ(result.materials[2].subsurfaceWeight, 0.0f);
}

// Their textures too. The colour and the roughness of the sheen are as the file
// has them; how much smoother a surface is one way goes by its roughness, so
// for the anisotropy both are worked out for each pixel.
TEST(PhModelMaterialImport, GltfSheenAndAnisotropyTexturesReachTheDescription) {
  ModelFixture fixture;
  // Two by two of the roughness, in green, and four by four of the anisotropy.
  PhImage rough(2, 2, PhPixelFormat::RGB8);
  const float roughnesses[] = {0.2f, 0.4f, 0.6f, 1.0f};
  for (int i = 0; i < 4; ++i)
    rough.setPixel(i % 2, i / 2, PhColor(0.6f, roughnesses[i], 0.8f, 1.0f));
  PhImage ways(4, 4, PhPixelFormat::RGB8);
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x)
      ways.setPixel(x, y, PhColor(0.0f, 0.4f, (y * 4 + x) / 15.0f, 1.0f));
  if (!PhWriteImage((fixture.dir() / "rough.png").string(), rough) ||
      !PhWriteImage((fixture.dir() / "ways.png").string(), ways) ||
      fixture.writePng("sheen.png").empty())
    GTEST_SKIP() << "no PNG encoder available";

  const std::string path = fixture.write("mapped.gltf", gltfWithMaterials(
                                                            R"([{
    "name": "Velvet",
    "extensions": {
      "KHR_materials_sheen": {
        "sheenColorFactor": [0.8, 0.4, 0], "sheenRoughnessFactor": 0.6,
        "sheenColorTexture": {"index": 2}, "sheenRoughnessTexture": {"index": 2}
      }
    }
  }, {
    "name": "Both",
    "pbrMetallicRoughness": {
      "roughnessFactor": 0.9, "metallicFactor": 0.7,
      "metallicRoughnessTexture": {"index": 0}
    },
    "occlusionTexture": {"index": 0},
    "extensions": {
      "KHR_materials_anisotropy": {
        "anisotropyStrength": 0.8, "anisotropyRotation": 1.5707963,
        "anisotropyTexture": {"index": 1}
      }
    }
  }, {
    "name": "Again",
    "pbrMetallicRoughness": {
      "roughnessFactor": 0.9, "metallicRoughnessTexture": {"index": 0}
    },
    "extensions": {
      "KHR_materials_anisotropy": {
        "anisotropyStrength": 0.8, "anisotropyTexture": {"index": 1}
      }
    }
  }, {
    "name": "Only its ways",
    "pbrMetallicRoughness": {"roughnessFactor": 0.5},
    "extensions": {
      "KHR_materials_anisotropy": {
        "anisotropyStrength": 1.0, "anisotropyTexture": {"index": 1}
      }
    }
  }, {
    "name": "Only its roughness",
    "pbrMetallicRoughness": {
      "metallicRoughnessTexture": {"index": 0}
    },
    "extensions": {"KHR_materials_anisotropy": {"anisotropyStrength": 0.5}}
  }, {
    "name": "Of nothing",
    "pbrMetallicRoughness": {"roughnessFactor": 0.5},
    "extensions": {
      "KHR_materials_sheen": {
        "sheenColorFactor": [1, 1, 1], "sheenColorTexture": {"index": 9}
      },
      "KHR_materials_anisotropy": {
        "anisotropyStrength": 0.5, "anisotropyTexture": {"index": -3}
      }
    }
  }])",
                                                            R"(,
  "samplers": [{"wrapS": 33071}],
  "textures": [{"source": 0}, {"source": 1, "sampler": 0}, {"source": 2}],
  "images": [{"uri": "rough.png"}, {"uri": "ways.png"}, {"uri": "sheen.png"}])"));

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.materials.size(), 6u);
  const auto &velvet = result.materials[0];
  EXPECT_EQ(velvet.fuzzColorMap, 2);
  EXPECT_EQ(velvet.fuzzRoughnessMap, 2);
  EXPECT_FLOAT_EQ(velvet.fuzzWeight, 0.8f);
  EXPECT_FLOAT_EQ(velvet.fuzzRoughness, 0.6f);
  EXPECT_EQ(velvet.specularRoughnessAnisotropyMap, -1);

  // The squares of the roughnesses a material comes to at a pixel, along and
  // across, by OpenPBR's rule.
  const auto pixel = [&](int map, int x, int y) {
    const Ph3dDecodeTexture &of = result.textures[map];
    const uint8_t *at = of.data.data() + (y * of.width + x) * of.channels;
    return PhColor(at[0] / 255.0f, at[1] / 255.0f, at[2] / 255.0f, 1.0f);
  };
  const auto expectAt = [&](const Ph3dDecodeMaterial &material, int x, int y,
                            float roughness, float strength) {
    SCOPED_TRACE(material.name + " at " + std::to_string(x) + ", " +
                 std::to_string(y));
    const float is = material.specularRoughness *
                     pixel(material.metalnessRoughnessMap, x, y).g;
    const float less =
        1.0f - material.specularRoughnessAnisotropy *
                   pixel(material.specularRoughnessAnisotropyMap, x, y).b;
    const float along = is * is * std::sqrt(2.0f / (1.0f + less * less));
    const float across = roughness * roughness;
    EXPECT_NEAR(along, across + (1.0f - across) * strength * strength, 0.012f);
    EXPECT_NEAR(along * less, across, 0.012f);
  };

  const auto &both = result.materials[1];
  ASSERT_GE(both.metalnessRoughnessMap, 3);
  ASSERT_GE(both.specularRoughnessAnisotropyMap, 3);
  EXPECT_EQ(both.geometryOcclusionMap, 0);
  EXPECT_FLOAT_EQ(both.baseMetalness, 0.7f);
  EXPECT_NEAR(both.geometryTangentRotation, 90.0f, 1e-3f);
  EXPECT_EQ(result.textures[both.metalnessRoughnessMap].wrapU,
            PhTextureWrap::Repeat);
  const Ph3dDecodeTexture &drawn =
      result.textures[both.specularRoughnessAnisotropyMap];
  EXPECT_EQ(drawn.wrapU, PhTextureWrap::ClampToEdge);
  ASSERT_EQ(drawn.width, 4);
  ASSERT_EQ(drawn.height, 4);
  // Of one size: between the pixels of the smaller, over its edges as well.
  const auto across = [&](int at, float one, float two) {
    const float share[] = {0.75f, 0.75f, 0.25f, 0.25f};
    return one * share[at] + two * (1.0f - share[at]);
  };
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x) {
      const float mixed =
          across(y, across(x, 0.2f, 0.4f), across(x, 0.6f, 1.0f));
      expectAt(both, x, y, 0.9f * mixed, 0.8f * (y * 4 + x) / 15.0f);
      EXPECT_NEAR(pixel(both.metalnessRoughnessMap, x, y).b, 0.8f, 0.003f);
      const PhColor way = pixel(both.specularRoughnessAnisotropyMap, x, y);
      EXPECT_NEAR(way.r, 0.0f, 0.003f);
      EXPECT_NEAR(way.g, 0.4f, 0.003f);
    }
  // Made once for all that are the same.
  EXPECT_EQ(result.materials[2].metalnessRoughnessMap,
            both.metalnessRoughnessMap);
  EXPECT_EQ(result.materials[2].specularRoughnessAnisotropyMap,
            both.specularRoughnessAnisotropyMap);

  const auto &ways4 = result.materials[3];
  ASSERT_GE(ways4.metalnessRoughnessMap, 3);
  expectAt(ways4, 0, 0, 0.5f, 0.0f);
  expectAt(ways4, 3, 3, 0.5f, 1.0f);
  EXPECT_FLOAT_EQ(pixel(ways4.metalnessRoughnessMap, 1, 1).b, 1.0f);

  const auto &uneven = result.materials[4];
  ASSERT_GE(uneven.specularRoughnessAnisotropyMap, 3);
  EXPECT_EQ(result.textures[uneven.metalnessRoughnessMap].width, 2);
  for (int i = 0; i < 4; ++i) {
    expectAt(uneven, i % 2, i / 2, roughnesses[i], 0.5f);
    // To the right.
    const PhColor way =
        pixel(uneven.specularRoughnessAnisotropyMap, i % 2, i / 2);
    EXPECT_NEAR(way.r, 1.0f, 0.003f);
    EXPECT_NEAR(way.g, 0.5f, 0.003f);
  }

  // And the materials that are made of it have them.
  PhSceneContainer3dResource model;
  ASSERT_TRUE(model.loadSource(path));
  const auto made = [&](int i) {
    return std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
        model.findMaterial("materials/" + std::to_string(i)));
  };
  const auto textured = [&](int i) {
    return model.findTexture("textures/" + std::to_string(i));
  };
  ASSERT_TRUE(made(0) && made(1));
  ASSERT_TRUE(textured(2));
  EXPECT_EQ(made(0)->fuzzColorMap().shared(), textured(2));
  EXPECT_EQ(made(0)->fuzzRoughnessMap().shared(), textured(2));
  EXPECT_EQ(made(0)->specularRoughnessAnisotropyMap().shared(), nullptr);
  ASSERT_TRUE(textured(both.specularRoughnessAnisotropyMap));
  EXPECT_EQ(made(1)->specularRoughnessAnisotropyMap().shared(),
            textured(both.specularRoughnessAnisotropyMap));
  EXPECT_EQ(made(1)->metalnessRoughnessMap().shared(),
            textured(both.metalnessRoughnessMap));

  // Names of textures that are not there are no textures.
  const auto &nothing = result.materials[5];
  EXPECT_EQ(nothing.fuzzColorMap, -1);
  EXPECT_EQ(nothing.specularRoughnessAnisotropyMap, -1);
  EXPECT_GT(nothing.specularRoughnessAnisotropy, 0.0f);
}

// Where a texture is to lie, each by itself.
TEST(PhModelMaterialImport, GltfTextureTransformsReachTheDescription) {
  ModelFixture fixture;
  PhImage rough(2, 1, PhPixelFormat::RGB8);
  rough.setPixel(0, 0, PhColor(1.0f, 0.4f, 1.0f, 1.0f));
  rough.setPixel(1, 0, PhColor(1.0f, 0.8f, 1.0f, 1.0f));
  PhImage ways(1, 2, PhPixelFormat::RGB8);
  ways.setPixel(0, 0, PhColor(1.0f, 0.4f, 0.0f, 1.0f));
  ways.setPixel(0, 1, PhColor(1.0f, 0.4f, 1.0f, 1.0f));
  if (!PhWriteImage((fixture.dir() / "rough.png").string(), rough) ||
      !PhWriteImage((fixture.dir() / "ways.png").string(), ways))
    GTEST_SKIP() << "no PNG encoder available";
  const std::string path = fixture.write("placed.gltf", gltfWithMaterials(
                                                            R"([{
    "name": "Cloth",
    "pbrMetallicRoughness": {
      "baseColorTexture": {"index": 0, "extensions": {
        "KHR_texture_transform": {"scale": [30, -30], "offset": [0, 1]}}},
      "metallicRoughnessTexture": {"index": 0}
    },
    "normalTexture": {"index": 0, "extensions": {
      "KHR_texture_transform": {"scale": [30, -30], "offset": [0, 1]}}},
    "extensions": {
      "KHR_materials_sheen": {
        "sheenColorFactor": [1, 1, 1],
        "sheenColorTexture": {"index": 0, "extensions": {
          "KHR_texture_transform": {
            "rotation": 1.5707963267, "scale": [0.5, 0.5], "offset": [0, 1]}}}
      }
    }
  }, {
    "name": "Of another set",
    "occlusionTexture": {"index": 0, "extensions": {
      "KHR_texture_transform": {"texCoord": 1, "scale": [2, 3]}}}
  }, {
    "name": "Brushed one way",
    "pbrMetallicRoughness": {
      "metallicRoughnessTexture": {"index": 0, "extensions": {
        "KHR_texture_transform": {"scale": [4, 4]}}}
    },
    "extensions": {
      "KHR_materials_anisotropy": {
        "anisotropyStrength": 1, "anisotropyTexture": {"index": 1}
      }
    }
  }, {"name": "Without any"}])",
                                                            R"(,
  "extensionsRequired": ["KHR_texture_transform"],
  "extensionsUsed": ["KHR_texture_transform"],
  "textures": [{"source": 0}, {"source": 1}],
  "images": [{"uri": "rough.png"}, {"uri": "ways.png"}])"));

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.materials.size(), 4u);
  // The way most of them lie is the material's.
  const auto &cloth = result.materials[0];
  EXPECT_EQ(cloth.placement, (PhUvPlacement{{30.0f, -30.0f}, {0.0f, 1.0f}}));
  ASSERT_EQ(cloth.mapPlacements.size(), 2u);
  EXPECT_EQ(cloth.mapPlacements[0],
            (PhMapPlacement{PhPbrMap::MetalnessRoughness, {}}));
  EXPECT_EQ(cloth.mapPlacements[1].map, PhPbrMap::FuzzColor);
  // The example the extension is explained with: the lower left quarter of the
  // picture, turned clockwise.
  const PhUvPlacement &quarter = cloth.mapPlacements[1].placement;
  EXPECT_NEAR(quarter.rotation, 90.0f, 1e-3f);
  const auto expectAt = [&](PhVector2f uv, float u, float v) {
    const PhVector2f at = quarter.at(uv);
    EXPECT_NEAR(at.x(), u, 1e-5f);
    EXPECT_NEAR(at.y(), v, 1e-5f);
  };
  expectAt({0.0f, 0.0f}, 0.0f, 1.0f);
  expectAt({1.0f, 0.0f}, 0.0f, 0.5f);
  expectAt({1.0f, 1.0f}, 0.5f, 0.5f);

  EXPECT_EQ(result.materials[1].placement,
            (PhUvPlacement{{2.0f, 3.0f}, {0.0f, 0.0f}, 0.0f, 1}));
  EXPECT_TRUE(result.materials[1].mapPlacements.empty());
  EXPECT_EQ(result.materials[3].placement, PhUvPlacement());

  // Where the roughness and the anisotropy lie differently, no pixel of the
  // one belongs to one of the other: each is as large as it was, and goes by
  // what the other is on the whole.
  const auto &brushed = result.materials[2];
  ASSERT_GE(brushed.metalnessRoughnessMap, 2);
  const Ph3dDecodeTexture &surface =
      result.textures[brushed.metalnessRoughnessMap];
  const Ph3dDecodeTexture &way =
      result.textures[brushed.specularRoughnessAnisotropyMap];
  EXPECT_EQ(surface.width, 2);
  EXPECT_EQ(surface.height, 1);
  EXPECT_EQ(way.width, 1);
  EXPECT_EQ(way.height, 2);
  const auto roughnessOf = [](float roughness, float strength) {
    Ph3dDecodeMaterial of;
    const float across = roughness * roughness;
    of.setRoughnessEachWay(across + (1.0f - across) * strength * strength,
                           across);
    return of;
  };
  EXPECT_NEAR(surface.data[1] / 255.0f,
              roughnessOf(0.4f, 0.5f).specularRoughness, 0.01f);
  EXPECT_NEAR(surface.data[4] / 255.0f,
              roughnessOf(0.8f, 0.5f).specularRoughness, 0.01f);
  EXPECT_EQ(way.data[2], 0);
  EXPECT_NEAR(way.data[5] / 255.0f,
              roughnessOf(0.6f, 1.0f).specularRoughnessAnisotropy, 0.01f);
  EXPECT_EQ(brushed.placement, (PhUvPlacement{{4.0f, 4.0f}}));
  ASSERT_EQ(brushed.mapPlacements.size(), 1u);
  EXPECT_EQ(brushed.mapPlacements[0],
            (PhMapPlacement{PhPbrMap::SpecularRoughnessAnisotropy, {}}));

  // And the material that is made of it has them, and keeps them when saved.
  PhSceneContainer3dResource model;
  ASSERT_TRUE(model.loadSource(path));
  const auto made = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      model.findMaterial("materials/0"));
  ASSERT_TRUE(made);
  EXPECT_EQ(made->placementOf(PhPbrMap::BaseColor), cloth.placement);
  EXPECT_EQ(made->placementOf(PhPbrMap::MetalnessRoughness), PhUvPlacement());
  EXPECT_EQ(made->placementOf(PhPbrMap::FuzzColor), quarter);
  PhPbrMaterial3dResource again;
  auto *type = PhTypeRegistry::getType<PhPbrMaterial3dResource>();
  ASSERT_TRUE(PhSerializer::deserializeFromString(
      &again, type,
      PhSerializer::serializeToString(made.get(), type,
                                      PhSerializer::Format::TOML),
      PhSerializer::Format::TOML));
  EXPECT_EQ(again.placementOf(PhPbrMap::BaseColor), cloth.placement);
  EXPECT_EQ(again.mapPlacements(), cloth.mapPlacements);
}

TEST(PhModelMaterialImport, GltfCoatTexturesReachTheMaterial) {
  ModelFixture fixture;
  if (fixture.writePng("a.png").empty())
    GTEST_SKIP() << "no PNG encoder available";
  const std::string path = fixture.write("coat.gltf", gltfWithMaterials(R"([{
    "normalTexture": {"index": 0},
    "extensions": {
      "KHR_materials_clearcoat": {
        "clearcoatFactor": 0.8, "clearcoatRoughnessFactor": 0.4,
        "clearcoatTexture": {"index": 1},
        "clearcoatRoughnessTexture": {"index": 1, "extensions": {
          "KHR_texture_transform": {"scale": [2, 3]}}},
        "clearcoatNormalTexture": {"index": 2, "texCoord": 1}
      }
    }
  }, {
    "extensions": {"KHR_materials_clearcoat": {"clearcoatFactor": 1}}
  }, {
    "extensions": {
      "KHR_materials_clearcoat": {
        "clearcoatTexture": {"index": 1}, "clearcoatNormalTexture": {"index": 2}
      }
    }
  }])",
                                                                        R"(,
  "textures": [{"source": 0}, {"source": 0}, {"source": 0}],
  "images": [{"uri": "a.png"}])"));
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.materials.size(), 3u);
  const auto &all = result.materials[0];
  EXPECT_FLOAT_EQ(all.coatWeight, 0.8f);
  EXPECT_FLOAT_EQ(all.coatRoughness, 0.4f);
  EXPECT_EQ(all.normalMap, 0);
  EXPECT_EQ(all.coatWeightMap, 1);
  EXPECT_EQ(all.coatRoughnessMap, 1);
  EXPECT_EQ(all.coatNormalMap, 2);
  EXPECT_EQ(all.placement, PhUvPlacement());
  PhUvPlacement second;
  second.uvSet = 1;
  EXPECT_EQ(all.mapPlacements, (std::vector<PhMapPlacement>{
                                   {PhPbrMap::CoatRoughness, {{2.0f, 3.0f}}},
                                   {PhPbrMap::CoatNormal, second}}));
  // One that says nothing of its roughness is smooth.
  EXPECT_FLOAT_EQ(result.materials[1].coatRoughness, 0.0f);
  EXPECT_EQ(result.materials[1].coatNormalMap, -1);
  // Without a coat its textures are nobody's.
  EXPECT_FLOAT_EQ(result.materials[2].coatWeight, 0.0f);
  EXPECT_EQ(result.materials[2].coatWeightMap, -1);
  EXPECT_EQ(result.materials[2].coatNormalMap, -1);

  PhSceneContainer3dResource model;
  ASSERT_TRUE(model.loadSource(path));
  const auto made = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      model.findMaterial("materials/0"));
  ASSERT_TRUE(made);
  ASSERT_TRUE(model.findTexture("textures/2"));
  EXPECT_EQ(made->coatWeightMap().shared(), model.findTexture("textures/1"));
  EXPECT_EQ(made->coatRoughnessMap().shared(), model.findTexture("textures/1"));
  EXPECT_EQ(made->coatNormalMap().shared(), model.findTexture("textures/2"));
}

// A line's colours are light in the file and drawn as they are given here, so
// they arrive as they are seen. A mesh's stay light: it is lit.
TEST(PhModelMaterialImport, GltfLinesAreShownInTheirColours) {
  ModelFixture fixture;
  const std::string path = fixture.write("lines.gltf", R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}],
  "meshes": [{"primitives": [
    {"attributes": {"POSITION": 0, "COLOR_0": 1}, "material": 0, "mode": 1},
    {"attributes": {"POSITION": 0, "COLOR_0": 1}, "material": 0,
     "indices": 2, "mode": 4}
  ]}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 2, "type": "VEC3",
     "min": [0,0,0], "max": [1,0,0]},
    {"bufferView": 1, "componentType": 5126, "count": 2, "type": "VEC4"},
    {"bufferView": 2, "componentType": 5121, "count": 3, "type": "SCALAR"}
  ],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 24},
    {"buffer": 0, "byteOffset": 24, "byteLength": 32},
    {"buffer": 0, "byteOffset": 0, "byteLength": 3}
  ],
  "buffers": [{
    "byteLength": 56,
    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAACAPgAAAAAAAAA/AAAAPwAAgD8AAIA/AACAPwAAgD8="
  }],
  "materials": [{"pbrMetallicRoughness": {
    "baseColorFactor": [0.5, 0.25, 1, 0.5]}}]
})");
  PhSceneContainer3dResource model;
  ASSERT_TRUE(model.loadSource(path));
  ASSERT_EQ(model.primitives().size(), 2u);

  const auto firstColor = [&](size_t primitive) {
    const auto mesh = model.findMesh(model.primitives()[primitive].meshId);
    return reinterpret_cast<const PhMesh3d::Vertex *>(
               mesh->mesh()->vertexData().data())
        ->color;
  };
  const auto seen = [](float light) { return std::pow(light, 1.0f / 2.2f); };
  const PhColor onLine = firstColor(0);
  EXPECT_NEAR(onLine.r, seen(0.25f), 1e-4f);
  EXPECT_EQ(onLine.g, 0.0f);
  EXPECT_NEAR(onLine.b, seen(0.5f), 1e-4f);
  EXPECT_EQ(onLine.a, 0.5f);
  EXPECT_EQ(firstColor(1), PhColor(0.25f, 0.0f, 0.5f, 0.5f));

  const auto lines = std::dynamic_pointer_cast<PhUnlitMaterial3dResource>(
      model.findMaterial(model.primitives()[0].materialId));
  ASSERT_NE(lines, nullptr);
  EXPECT_NEAR(lines->baseColor().r, seen(0.5f), 1e-4f);
  EXPECT_NEAR(lines->baseColor().g, seen(0.25f), 1e-4f);
  EXPECT_NEAR(lines->baseColor().b, 1.0f, 1e-4f);
  EXPECT_EQ(lines->baseColor().a, 0.5f);
  const auto mesh = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      model.findMaterial(model.primitives()[1].materialId));
  ASSERT_NE(mesh, nullptr);
  EXPECT_EQ(mesh->baseColor(), PhColor(0.5f, 0.25f, 1.0f, 0.5f));
}

// What was photographed with its light on it is shown as it is: its colours as
// seen, and its map where the file lays it.
TEST(PhModelMaterialImport, GltfUnlitIsShownAsItIs) {
  ModelFixture fixture;
  const std::string path = fixture.write("scan.gltf", R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}],
  "meshes": [{"primitives": [
    {"attributes": {"POSITION": 0, "TEXCOORD_0": 1}, "material": 0},
    {"attributes": {"POSITION": 0, "TEXCOORD_0": 1}, "material": 1}]}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
     "min": [0, 0, 0], "max": [1, 1, 0]},
    {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC2"}],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 36},
    {"buffer": 0, "byteOffset": 12, "byteLength": 24}],
  "buffers": [{
    "byteLength": 36,
    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAACAPgAAgD8AAAAA"
  }],
  "images": [{"uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg=="}],
  "textures": [{"source": 0}],
  "materials": [{
    "pbrMetallicRoughness": {
      "baseColorFactor": [0.5, 0.25, 1, 1],
      "baseColorTexture": {"index": 0, "extensions": {
        "KHR_texture_transform": {"scale": [2, 2], "offset": [0.5, 0]}}}},
    "doubleSided": true, "alphaMode": "MASK", "alphaCutoff": 0.3,
    "extensions": {"KHR_materials_unlit": {}}
  }, {}],
  "extensionsRequired": ["KHR_materials_unlit"],
  "extensionsUsed": ["KHR_materials_unlit"]
})");
  PhSceneContainer3dResource model;
  ASSERT_TRUE(model.loadSource(path));
  ASSERT_EQ(model.primitives().size(), 2u);

  const auto scan = std::dynamic_pointer_cast<PhUnlitMaterial3dResource>(
      model.findMaterial(model.primitives()[0].materialId));
  ASSERT_NE(scan, nullptr);
  EXPECT_NEAR(scan->baseColor().r, std::pow(0.5f, 1.0f / 2.2f), 1e-4f);
  EXPECT_NEAR(scan->baseColor().b, 1.0f, 1e-4f);
  EXPECT_TRUE(scan->baseColorMap());
  EXPECT_TRUE(scan->doubleSided());
  EXPECT_FLOAT_EQ(scan->alphaCutoff(), 0.3f);
  EXPECT_NE(std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
                model.findMaterial(model.primitives()[1].materialId)),
            nullptr);

  // By the same coordinates, one's twice as close and moved.
  const auto second = [&](size_t primitive) {
    const auto mesh = model.findMesh(model.primitives()[primitive].meshId);
    return reinterpret_cast<const PhMesh3d::Vertex *>(
               mesh->mesh()->vertexData().data())[0]
        .texCoord;
  };
  EXPECT_NEAR(second(0).x(), second(1).x() * 2.0f + 0.5f, 1e-5f);
  EXPECT_NEAR(second(0).y(), second(1).y() * 2.0f, 1e-5f);
}

// A mesh's second texture coordinates, and the maps that go by them.
TEST(PhModelMaterialImport, GltfSecondTextureCoordinatesReachTheMesh) {
  ModelFixture fixture;
  if (fixture.writePng("a.png").empty())
    GTEST_SKIP() << "no PNG encoder available";
  // The triangle's corners are its coordinates too: 0, 0; 1, 0; 0, 1.
  const std::string path = fixture.write("second.gltf", R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}],
  "meshes": [{"primitives": [
    {"attributes": {"POSITION": 0, "TEXCOORD_1": 1}, "material": 0},
    {"attributes": {"POSITION": 0}, "material": 0}
  ]}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
     "min": [0,0,0], "max": [1,1,0]},
    {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC2"}
  ],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 36},
    {"buffer": 0, "byteOffset": 0, "byteLength": 36, "byteStride": 12}
  ],
  "buffers": [{
    "byteLength": 36,
    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"
  }],
  "materials": [{
    "pbrMetallicRoughness": {
      "baseColorTexture": {"index": 0},
      "metallicRoughnessTexture": {"index": 0, "texCoord": 0}
    },
    "occlusionTexture": {"index": 0, "texCoord": 1}
  }, {
    "normalTexture": {"index": 0, "texCoord": 1, "extensions": {
      "KHR_texture_transform": {"texCoord": 0, "offset": [0.5, 0]}}},
    "emissiveTexture": {"index": 0, "texCoord": 2}
  }],
  "textures": [{"source": 0}],
  "images": [{"uri": "a.png"}]
})");
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "gltf", result));
  ASSERT_EQ(result.primitives.size(), 2u);
  EXPECT_EQ(result.primitives[0].mesh.secondTexCoords,
            (std::vector<PhVector2f>{{0, 0}, {1, 0}, {0, 1}}));
  EXPECT_TRUE(result.primitives[1].mesh.secondTexCoords.empty());
  const auto &occluded = result.materials[0];
  EXPECT_EQ(occluded.placement, PhUvPlacement());
  ASSERT_EQ(occluded.mapPlacements.size(), 1u);
  EXPECT_EQ(occluded.mapPlacements[0].map, PhPbrMap::GeometryOcclusion);
  EXPECT_EQ(occluded.mapPlacements[0].placement.uvSet, 1);
  // What the transform says stands before what the texture says; of a third
  // set there is nothing to go by but the first.
  EXPECT_EQ(result.materials[1].placement.uvSet, 0);
  ASSERT_EQ(result.materials[1].mapPlacements.size(), 1u);
  EXPECT_EQ(result.materials[1].mapPlacements[0].placement.uvSet, 0);

  PhSceneContainer3dResource model;
  ASSERT_TRUE(model.loadSource(path));
  const auto mesh = model.findMesh("meshes/0");
  ASSERT_NE(mesh, nullptr);
  EXPECT_TRUE(mesh->mesh()->hasSecondTexCoords());
  EXPECT_EQ(mesh->mesh()->secondTexCoords(),
            result.primitives[0].mesh.secondTexCoords);
}

// An FBX's textures name the set they lie by, and each mesh has its own by that
// name or has not.
TEST(PhModelMaterialImport, FbxTexturesLieByTheSetTheyName) {
  ModelFixture fixture;
  if (fixture.writePng("a.png").empty())
    GTEST_SKIP() << "no PNG encoder available";
  const auto uvs = [](int index, const std::string &name,
                      const std::string &values) {
    return "LayerElementUV: " + std::to_string(index) + " {\n Name: \"" + name +
           "\"\n MappingInformationType: \"ByPolygonVertex\"\n"
           " ReferenceInformationType: \"Direct\"\n UV: *6 {\n a: " +
           values + "\n }\n}\n";
  };
  const auto layer = [](int index) {
    const std::string n = std::to_string(index);
    return "Layer: " + n +
           " {\n LayerElement:  {\n Type: \"LayerElementUV\"\n"
           " TypedIndex: " +
           n + "\n }\n}\n";
  };
  const auto geometry = [](int id, const std::string &more) {
    return "Geometry: " + std::to_string(id) + R"(, "Geometry::Tri", "Mesh" {
  Vertices: *9 {
   a: 0,0,0,1,0,0,0,1,0
  }
  PolygonVertexIndex: *3 {
   a: 0,1,-3
  }
)" + more + "}\n";
  };
  const auto texture = [](int id, const std::string &set) {
    return "Texture: " + std::to_string(id) + ", \"Texture::" + set +
           "\", \"\" {\n RelativeFilename: \"a.png\"\n Properties70:  {\n"
           "  P: \"UVSet\", \"KString\", \"\", \"\", \"" +
           set + "\"\n }\n}\n";
  };
  const auto named = [](const std::string &kind, int id,
                        const std::string &name, const std::string &as) {
    return kind + ": " + std::to_string(id) + ", \"" + kind + "::" + name +
           "\", \"" + as + "\" {\n}\n";
  };
  const auto put = [](int child, int parent, const std::string &on = {}) {
    return std::string(on.empty() ? "C: \"OO\"," : "C: \"OP\",") +
           std::to_string(child) + "," + std::to_string(parent) +
           (on.empty() ? "" : ", \"" + on + "\"") + "\n";
  };
  const std::string own = "0,0,1,0,0,1";
  const std::string light = "0.5,0.5,0.75,0.5,0.5,0.75";
  const std::string path = fixture.write(
      "sets.fbx",
      R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
 FBXHeaderVersion: 1003
 FBXVersion: 7400
}
GlobalSettings:  {
 Version: 1000
 Properties70:  {
  P: "UpAxis", "int", "Integer", "",1
  P: "UpAxisSign", "int", "Integer", "",1
  P: "FrontAxis", "int", "Integer", "",2
  P: "FrontAxisSign", "int", "Integer", "",1
  P: "CoordAxis", "int", "Integer", "",0
  P: "CoordAxisSign", "int", "Integer", "",1
  P: "UnitScaleFactor", "double", "Number", "",100
 }
}
Objects:  {
)" +
          geometry(10, uvs(0, "UVMap", own) + uvs(1, "Light", light) +
                           layer(0) + layer(1)) +
          geometry(11, uvs(0, "Other", own) + layer(0)) +
          named("Model", 20, "Both", "Mesh") +
          named("Model", 21, "One", "Mesh") +
          named("Model", 22, "Turned", "Mesh") +
          named("Model", 23, "Unasked", "Mesh") +
          named("Material", 30, "Lit", "") +
          named("Material", 31, "Turned", "") +
          named("Material", 32, "Plain", "") + texture(40, "UVMap") +
          texture(41, "Light") + texture(42, "default") +
          "}\nConnections:  {\n" + put(20, 0) + put(21, 0) + put(22, 0) +
          put(23, 0) + put(10, 20) + put(11, 21) + put(10, 22) + put(10, 23) +
          put(30, 20) + put(30, 21) + put(31, 22) + put(32, 23) +
          put(40, 30, "DiffuseColor") + put(41, 30, "EmissiveColor") +
          put(41, 31, "DiffuseColor") + put(42, 32, "DiffuseColor") + "}\n");
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "fbx", result));
  const auto meshOf = [&](const std::string &name) -> const Ph3dDecodeMesh & {
    for (const Ph3dDecodeNode &node : result.nodes)
      if (node.name == name)
        return result.primitives.at(node.primitives.at(0)).mesh;
    ADD_FAILURE() << name;
    return result.primitives.at(0).mesh;
  };
  const auto materialOf =
      [&](const std::string &name) -> const Ph3dDecodeMaterial & {
    for (const Ph3dDecodeMaterial &material : result.materials)
      if (material.name == name)
        return material;
    ADD_FAILURE() << name;
    return result.materials.at(0);
  };
  using Corners = std::vector<PhVector2f>;
  const auto firstOf = [](const Ph3dDecodeMesh &mesh) {
    Corners corners;
    for (const Ph3dDecodeVertex &vertex : mesh.vertices)
      corners.push_back(vertex.texCoord);
    return corners;
  };
  // Up is down in the file. The winding may be turned: which corner is which,
  // its place says.
  const auto laid = [](const Ph3dDecodeMesh &mesh, float from, float size) {
    Corners corners;
    for (const Ph3dDecodeVertex &vertex : mesh.vertices)
      corners.push_back({from + size * vertex.position.x(),
                         1.0f - from - size * vertex.position.y()});
    return corners;
  };

  const Ph3dDecodeMesh &both = meshOf("Both");
  EXPECT_EQ(firstOf(both), laid(both, 0.0f, 1.0f));
  EXPECT_EQ(both.secondTexCoords, laid(both, 0.5f, 0.25f));
  PhUvPlacement second;
  second.uvSet = 1;
  EXPECT_EQ(materialOf("Lit").mapPlacements,
            (std::vector<PhMapPlacement>{{PhPbrMap::EmissionColor, second}}));

  // One that has neither has its one for both.
  const Ph3dDecodeMesh &one = meshOf("One");
  EXPECT_EQ(firstOf(one), laid(one, 0.0f, 1.0f));
  EXPECT_EQ(one.secondTexCoords, firstOf(one));

  // The set a material's first map names is the first here.
  const Ph3dDecodeMesh &turned = meshOf("Turned");
  EXPECT_EQ(firstOf(turned), laid(turned, 0.5f, 0.25f));
  EXPECT_EQ(turned.secondTexCoords, laid(turned, 0.0f, 1.0f));
  EXPECT_TRUE(materialOf("Turned").mapPlacements.empty());

  // A name that is no set's is that of the usual one.
  const Ph3dDecodeMesh &plain = meshOf("Unasked");
  EXPECT_GE(materialOf("Plain").baseColorMap, 0);
  EXPECT_EQ(firstOf(plain), laid(plain, 0.0f, 1.0f));
  EXPECT_EQ(plain.secondTexCoords, laid(plain, 0.5f, 0.25f));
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

// A texture stands in the place of the number the file has beside it.
TEST(PhModelMaterialImport, FbxCoatTexturesReachTheMaterial) {
  ModelFixture fixture;
  if (fixture.writePng("a.png").empty() ||
      fixture.writeGreyPng("grey.png", 90).empty())
    GTEST_SKIP() << "no PNG encoder available";
  // 3ds Max's Physical Material, which is known by these.
  const auto material =
      [](int id, const std::string &name, const std::string &numbers) {
        return "Material: " + std::to_string(id) + ", \"Material::" + name +
               R"(", "" {
 Properties70:  {
  P: "3dsMax|ClassIDa", "int", "Integer", "",1030429932
  P: "3dsMax|ClassIDb", "int", "Integer", "",-559038463
)" + numbers + " }\n}\n";
      };
  const auto number = [](const std::string &name, const std::string &value) {
    return "  P: \"3dsMax|Parameters|" + name + "\", \"Float\", \"\", \"A\"," +
           value + "\n";
  };
  const auto texture = [](int id, const std::string &file) {
    return "Texture: " + std::to_string(id) + ", \"Texture::" + file +
           "\", \"\" {\n RelativeFilename: \"" + file + "\"\n}\n";
  };
  const auto put = [](int child, int parent, const std::string &on) {
    return "C: \"OP\"," + std::to_string(child) + "," + std::to_string(parent) +
           ", \"3dsMax|Parameters|" + on + "\"\n";
  };
  // What it calls roughness is then how glossy it is.
  const std::string glossy = "  P: \"3dsMax|Parameters|coat_roughness_inv\", "
                             "\"Bool\", \"\", \"A\",1\n";
  const std::string off = "  P: \"3dsMax|Parameters|coat_roughness_map_on\", "
                          "\"Bool\", \"\", \"A\",0\n";
  const std::string path = fixture.write(
      "coat.fbx",
      R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
 FBXHeaderVersion: 1003
 FBXVersion: 7400
}
Objects:  {
)" +
          material(30, "All",
                   number("coating", "0") + number("coat_roughness", "0.3")) +
          material(31, "Bumpy",
                   number("coating", "0.5") + number("coat_roughness", "0.3")) +
          material(32, "Bare", number("coating", "0")) +
          material(33, "Glossy",
                   number("coating", "1") + number("coat_roughness", "0.8") +
                       glossy) +
          material(34, "Glossy Map",
                   number("coating", "1") + number("coat_roughness", "0.8") +
                       glossy) +
          material(35, "Glossy Map Off",
                   number("coating", "1") + number("coat_roughness", "0.8") +
                       glossy + off) +
          texture(40, "a.png") + texture(41, "grey.png") +
          "}\nConnections:  {\n" + put(41, 30, "coating_map") +
          put(41, 30, "coat_roughness_map") + put(40, 30, "coat_bump_map") +
          put(41, 31, "coat_bump_map") + put(40, 32, "coat_bump_map") +
          put(41, 34, "coat_roughness_map") +
          put(41, 35, "coat_roughness_map") + "}\n");
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "fbx", result));
  ASSERT_EQ(result.materials.size(), 6u);
  const auto &all = result.materials[0];
  EXPECT_EQ(all.name, "All");
  EXPECT_FLOAT_EQ(all.coatWeight, 1.0f);
  EXPECT_FLOAT_EQ(all.coatRoughness, 1.0f);
  ASSERT_GE(all.coatWeightMap, 0);
  EXPECT_EQ(all.coatRoughnessMap, all.coatWeightMap);
  EXPECT_GE(all.coatNormalMap, 0);
  EXPECT_NE(all.coatNormalMap, all.coatWeightMap);
  // Red is read for the one and green for the other.
  const auto &grey = result.textures[all.coatWeightMap];
  ASSERT_EQ(grey.channels, 3);
  ASSERT_EQ(grey.data.size(), 3u);
  EXPECT_EQ(grey.data.data()[0], 90);
  EXPECT_EQ(grey.data.data()[1], 90);
  // One of heights is no normal map.
  EXPECT_FLOAT_EQ(result.materials[1].coatWeight, 0.5f);
  EXPECT_FLOAT_EQ(result.materials[1].coatRoughness, 0.3f);
  EXPECT_EQ(result.materials[1].coatNormalMap, -1);
  // Without a coat its texture is nobody's.
  const auto &bare = result.materials[2];
  EXPECT_FLOAT_EQ(bare.coatWeight, 0.0f);
  EXPECT_EQ(bare.coatNormalMap, -1);
  // The glossier, the less rough; the picture itself stays as it is for others.
  EXPECT_NEAR(result.materials[3].coatRoughness, 0.2f, 1e-6f);
  EXPECT_EQ(result.materials[3].coatRoughnessMap, -1);
  const auto &glossyMap = result.materials[4];
  EXPECT_FLOAT_EQ(glossyMap.coatRoughness, 1.0f);
  ASSERT_GE(glossyMap.coatRoughnessMap, 0);
  EXPECT_NE(glossyMap.coatRoughnessMap, all.coatRoughnessMap);
  const auto &turned = result.textures[glossyMap.coatRoughnessMap];
  ASSERT_EQ(turned.channels, 3);
  EXPECT_EQ(turned.data.data()[1], 255 - 90);
  EXPECT_EQ(result.textures[all.coatRoughnessMap].data.data()[1], 90);
  EXPECT_NEAR(result.materials[5].coatRoughness, 0.2f, 1e-6f);
  EXPECT_EQ(result.materials[5].coatRoughnessMap, -1);
}

// 3ds Max's materials may have how glossy they are under the name of roughness.
TEST(PhModelMaterialImport, FbxGlossinessIsTurnedIntoRoughness) {
  const auto property = [](const std::string &name, const std::string &value) {
    return "  P: \"3dsMax|" + name + "\", \"Float\", \"\", \"A\"," + value +
           "\n";
  };
  const auto material = [&](int id, const std::string &name,
                            const std::string &a, const std::string &b,
                            const std::string &rest) {
    return "Material: " + std::to_string(id) + ", \"Material::" + name +
           "\", \"\" {\n Properties70:  {\n"
           "  P: \"3dsMax|ClassIDa\", \"int\", \"Integer\", \"\"," +
           a + "\n  P: \"3dsMax|ClassIDb\", \"int\", \"Integer\", \"\"," + b +
           "\n" + rest + " }\n}\n";
  };
  const auto physical = [&](int id, const std::string &name,
                            const std::string &rest) {
    return material(id, name, "1030429932", "-559038463",
                    property("Parameters|roughness", "0.8") + rest);
  };
  ModelFixture fixture;
  const std::string path = fixture.write(
      "glossy.fbx",
      R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
 FBXHeaderVersion: 1003
 FBXVersion: 7400
}
Objects:  {
)" + physical(30, "Rough", property("Parameters|roughness_inv", "0")) +
          physical(31, "Glossy", property("Parameters|roughness_inv", "1")) +
          // Those for games, where 1 says glossy and 2 rough.
          material(32, "Glossy PBR", "-804315648", "31173939",
                   property("main|glossiness", "0.7") +
                       property("main|useGlossiness", "1")) +
          material(33, "Rough PBR", "-804315648", "-1099438848",
                   property("main|roughness", "0.7") +
                       property("main|useGlossiness", "2")) +
          "}\n");
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "fbx", result));
  ASSERT_EQ(result.materials.size(), 4u);
  EXPECT_NEAR(result.materials[0].specularRoughness, 0.8f, 1e-6f);
  EXPECT_NEAR(result.materials[1].specularRoughness, 0.2f, 1e-6f);
  EXPECT_NEAR(result.materials[2].specularRoughness, 0.3f, 1e-6f);
  EXPECT_NEAR(result.materials[3].specularRoughness, 0.7f, 1e-6f);
}

// Roughness is green and metalness blue of one texture here, which most
// programs have a grey one each for.
TEST(PhModelMaterialImport, FbxRoughnessAndMetalnessTexturesBecomeOne) {
  ModelFixture fixture;
  if (fixture.writePng("both.png", {0.2f, 0.4f, 0.8f, 1.0f}).empty() ||
      fixture.writeGreyPng("rough.png", 90).empty() ||
      fixture.writeGreyPng("metal.png", 200).empty())
    GTEST_SKIP() << "no PNG encoder available";
  const auto number = [](const std::string &name, const std::string &value) {
    return "  P: \"3dsMax|Parameters|" + name + "\", \"Float\", \"\", \"A\"," +
           value + "\n";
  };
  const auto material = [&](int id, const std::string &rest) {
    return "Material: " + std::to_string(id) + R"(, "Material::M", "" {
 Properties70:  {
  P: "3dsMax|ClassIDa", "int", "Integer", "",1030429932
  P: "3dsMax|ClassIDb", "int", "Integer", "",-559038463
)" + number("roughness", "0.3") +
           number("metalness", "0.25") + rest + " }\n}\n";
  };
  const auto texture = [](int id, const std::string &file) {
    return "Texture: " + std::to_string(id) + ", \"Texture::" + file +
           "\", \"\" {\n RelativeFilename: \"" + file + "\"\n}\n";
  };
  const auto put = [](int child, int parent, const std::string &on) {
    return "C: \"OP\"," + std::to_string(child) + "," + std::to_string(parent) +
           ", \"" + on + "\"\n";
  };
  const std::string rough = "3dsMax|Parameters|roughness_map";
  const std::string metal = "3dsMax|Parameters|metalness_map";
  const std::string glossy = number("roughness_inv", "1");
  const std::string path = fixture.write(
      "rough.fbx",
      R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
 FBXHeaderVersion: 1003
 FBXVersion: 7400
}
Objects:  {
)" + material(30, "") +
          material(31, glossy) + material(32, "") + material(33, "") +
          material(34, "") + material(35, glossy) + material(36, "") + R"(
Material: 37, "Material::Old", "" {
 ShadingModel: "phong"
 Properties70:  {
  P: "ShininessExponent", "Number", "", "A",25
 }
}
)" + texture(40, "rough.png") +
          texture(41, "metal.png") + texture(42, "both.png") +
          texture(43, "both.png") + "}\nConnections:  {\n" +
          put(40, 30, rough) + put(41, 30, metal) + put(40, 31, rough) +
          put(41, 31, metal) + put(40, 32, rough) + put(41, 33, metal) +
          put(42, 34, rough) + put(43, 34, metal) + put(42, 35, rough) +
          put(42, 35, metal) + put(40, 36, rough) + put(41, 36, metal) +
          put(40, 37, "ShininessExponent") + "}\n");
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "fbx", result));
  ASSERT_EQ(result.materials.size(), 8u);
  const auto check = [&](int index, float roughness, float metalness, int green,
                         int blue) {
    SCOPED_TRACE(index);
    const auto &one = result.materials[index];
    EXPECT_FLOAT_EQ(one.specularRoughness, roughness);
    EXPECT_FLOAT_EQ(one.baseMetalness, metalness);
    ASSERT_GE(one.metalnessRoughnessMap, 0);
    const auto &map = result.textures[one.metalnessRoughnessMap];
    ASSERT_GE(map.channels, 3);
    EXPECT_NEAR(map.data.data()[1], green, 1);
    EXPECT_NEAR(map.data.data()[2], blue, 1);
  };
  check(0, 1.0f, 1.0f, 90, 200);
  check(1, 1.0f, 1.0f, 255 - 90, 200);
  // With one of them, the number of the other goes on as it is.
  check(2, 1.0f, 0.25f, 90, 255);
  check(3, 0.3f, 1.0f, 255, 200);
  // One image for both has them where glTF has.
  check(4, 1.0f, 1.0f, 102, 204);
  check(5, 1.0f, 1.0f, 255 - 102, 204);
  EXPECT_EQ(result.materials[6].metalnessRoughnessMap,
            result.materials[0].metalnessRoughnessMap)
      << "made once";
  // How sharp highlights are is not how rough.
  EXPECT_FLOAT_EQ(result.materials[7].specularRoughness, 0.5f);
  EXPECT_EQ(result.materials[7].metalnessRoughnessMap, -1);
}

// Blender's exporter writes Phong materials, from which its own come back;
// those of others stay what they are.
TEST(PhModelMaterialImport, FbxOfBlenderHasItsRoughnessAndMetalness) {
  ModelFixture fixture;
  if (fixture.writeGreyPng("rough.png", 90).empty() ||
      fixture.writeGreyPng("metal.png", 200).empty())
    GTEST_SKIP() << "no PNG encoder available";
  const auto material = [](int id, const std::string &specular,
                           const std::string &shininess,
                           const std::string &metalness,
                           const std::string &transparency) {
    const auto number = [](const std::string &name, const std::string &value) {
      return "  P: \"" + name + "\", \"Number\", \"\", \"A\"," + value + "\n";
    };
    return "Material: " + std::to_string(id) + R"(, "Material::M", "" {
 ShadingModel: "Phong"
 Properties70:  {
  P: "DiffuseColor", "Color", "", "A",0.2,0.4,0.6
  P: "SpecularColor", "Color", "", "A",0.2,0.4,0.6
)" + number("SpecularFactor", specular) +
           number("Shininess", shininess) +
           number("ShininessExponent", shininess) +
           number("ReflectionFactor", metalness) +
           number("TransparencyFactor", transparency) + " }\n}\n";
  };
  const auto texture = [](int id, const std::string &file) {
    return "Texture: " + std::to_string(id) + ", \"Texture::" + file +
           "\", \"\" {\n RelativeFilename: \"" + file + "\"\n}\n";
  };
  const auto fileBy = [&](const std::string &creator) {
    return R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
 FBXHeaderVersion: 1003
 FBXVersion: 7400
 Creator: ")" +
           creator + "\"\n}\nCreator: \"" + creator + R"("
Objects:  {
)" + material(30, "0.25", "49", "0.75", "0") +
           material(31, "0.1", "25", "0", "0.4") +
           material(32, "0.25", "25", "0", "0") +
           material(33, "0.25", "25", "0", "0") + texture(40, "rough.png") +
           texture(41, "metal.png") + R"(}
Connections:  {
C: "OP",40,31, "Shininess"
C: "OP",41,31, "ReflectionFactor"
C: "OP",40,32, "DiffuseColor"
C: "OP",40,32, "TransparencyFactor"
C: "OP",40,33, "DiffuseColor"
C: "OP",41,33, "TransparencyFactor"
}
)";
  };
  Ph3dDecodeResult result;
  ASSERT_TRUE(
      decode(fixture.write("blender.fbx",
                           fileBy("Blender (stable FBX IO) - 4.0.2 - 5.8.13")),
             "fbx", result));
  ASSERT_EQ(result.materials.size(), 4u);
  const auto &numbers = result.materials[0];
  EXPECT_NEAR(numbers.specularRoughness, 0.3f, 1e-5f);
  EXPECT_FLOAT_EQ(numbers.baseMetalness, 0.75f);
  EXPECT_FLOAT_EQ(numbers.baseColor.a, 1.0f);
  EXPECT_FALSE(numbers.transparent);
  EXPECT_FLOAT_EQ(numbers.specularWeight, 1.0f);
  EXPECT_FLOAT_EQ(numbers.specularColor.r, 1.0f);
  const auto &textured = result.materials[1];
  EXPECT_FLOAT_EQ(textured.specularRoughness, 1.0f);
  EXPECT_FLOAT_EQ(textured.baseMetalness, 1.0f);
  EXPECT_FLOAT_EQ(textured.baseColor.a, 0.6f);
  EXPECT_TRUE(textured.transparent);
  EXPECT_FLOAT_EQ(textured.specularWeight, 0.4f);
  ASSERT_GE(textured.metalnessRoughnessMap, 0);
  const auto &map = result.textures[textured.metalnessRoughnessMap];
  EXPECT_EQ(map.data.data()[1], 90);
  EXPECT_EQ(map.data.data()[2], 200);
  EXPECT_TRUE(result.materials[2].transparent) << "by its colour's texture";
  EXPECT_TRUE(result.materials[3].transparent) << "by one of its own";

  Ph3dDecodeResult other;
  ASSERT_TRUE(decode(fixture.write("other.fbx", fileBy("Somebody Else")), "fbx",
                     other));
  ASSERT_EQ(other.materials.size(), 4u);
  EXPECT_FLOAT_EQ(other.materials[0].baseMetalness, 0.0f);
  EXPECT_FLOAT_EQ(other.materials[1].specularWeight, 0.1f);
  EXPECT_FLOAT_EQ(other.materials[1].baseColor.a, 1.0f);
  EXPECT_EQ(other.materials[1].metalnessRoughnessMap, -1);
}

// What a colour is with nothing wired in is still written beside its texture:
// Blender's grey, and black for the light of what does not shine by itself.
TEST(PhModelMaterialImport, FbxTextureStandsInPlaceOfTheColor) {
  ModelFixture fixture;
  if (fixture.writePng("a.png").empty())
    GTEST_SKIP() << "no PNG encoder available";
  const auto material = [](int id, const std::string &rest) {
    return "Material: " + std::to_string(id) + R"(, "Material::M", "" {
 ShadingModel: "Phong"
 Properties70:  {
  P: "DiffuseColor", "Color", "", "A",0.8,0.8,0.8
  P: "EmissiveColor", "Color", "", "A",0,0,0
)" + rest + " }\n}\n";
  };
  const auto number = [](const std::string &name, const std::string &value) {
    return "  P: \"" + name + "\", \"Number\", \"\", \"A\"," + value + "\n";
  };
  const auto fileBy = [&](const std::string &creator) {
    return R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
 FBXHeaderVersion: 1003
 FBXVersion: 7400
 Creator: ")" +
           creator + "\"\n}\nCreator: \"" + creator + "\"\nObjects:  {\n" +
           material(30, "") +
           material(31, number("DiffuseFactor", "0.5") +
                            number("EmissiveFactor", "3") +
                            number("TransparencyFactor", "0.25")) +
           material(32, number("EmissiveFactor", "0")) + material(33, "") +
           R"(Texture: 40, "Texture::T", "" {
 RelativeFilename: "a.png"
}
Texture: 41, "Texture::Gone", "" {
 RelativeFilename: "gone.png"
}
}
Connections:  {
C: "OP",40,31, "DiffuseColor"
C: "OP",40,31, "EmissiveColor"
C: "OP",40,32, "DiffuseColor"
C: "OP",40,32, "EmissiveColor"
C: "OP",41,33, "DiffuseColor"
C: "OP",41,33, "EmissiveColor"
}
)";
  };
  // Blender's own is always 1, and is not read.
  for (const auto &[creator, howMuch] :
       {std::pair{"Blender (stable FBX IO) - 4.0.2 - 5.8.13", 1.0f},
        std::pair{"Somebody Else", 0.5f}}) {
    SCOPED_TRACE(creator);
    Ph3dDecodeResult result;
    ASSERT_TRUE(decode(fixture.write("m.fbx", fileBy(creator)), "fbx", result));
    ASSERT_EQ(result.materials.size(), 4u);
    // Without one, or without its file, the colour is what there is.
    for (const int index : {0, 3}) {
      SCOPED_TRACE(index);
      const auto &plain = result.materials[index];
      EXPECT_EQ(plain.baseColorMap, -1);
      EXPECT_FLOAT_EQ(plain.baseColor.r, 0.8f);
      EXPECT_FLOAT_EQ(plain.emissionLuminance, 0.0f);
    }
    const auto &textured = result.materials[1];
    EXPECT_GE(textured.baseColorMap, 0);
    EXPECT_FLOAT_EQ(textured.baseColor.r, howMuch) << "how much of it";
    EXPECT_FLOAT_EQ(textured.baseColor.b, howMuch);
    EXPECT_GE(textured.emissionColorMap, 0);
    EXPECT_FLOAT_EQ(textured.emissionColor.g, 1.0f);
    EXPECT_FLOAT_EQ(textured.emissionLuminance, 3.0f);
    const auto &dark = result.materials[2];
    EXPECT_FLOAT_EQ(dark.baseColor.g, 1.0f);
    EXPECT_FLOAT_EQ(dark.emissionLuminance, 0.0f) << "none of it";
  }
}

namespace {

// An FBX as `creator` writes it, whose original application is `application`.
std::string fbxBy(const std::string &creator, const std::string &application,
                  const std::string &objects, const std::string &connections) {
  return R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
 FBXHeaderVersion: 1003
 FBXVersion: 7400
 Creator: ")" +
         creator + R"("
 SceneInfo: "SceneInfo::GlobalInfo", "UserData" {
  Type: "UserData"
  Version: 100
  Properties70:  {
   P: "Original", "Compound", "", ""
   P: "Original|ApplicationName", "KString", "", "", ")" +
         application + "\"\n  }\n }\n}\nCreator: \"" + creator +
         "\"\nObjects:  {\n" + objects + "}\nConnections:  {\n" + connections +
         "}\n";
}

std::string fbxProperty(const std::string &name, const std::string &value) {
  const bool isColor = std::ranges::count(value, ',') == 2;
  return "  P: \"" + name +
         (isColor ? "\", \"Vector\", \"\", \"A\","
                  : "\", \"Number\", \"\", \"A\",") +
         value + "\n";
}

std::string fbxPhong(int id, const std::string &properties) {
  return "Material: " + std::to_string(id) +
         ", \"Material::M\", \"\" {\n ShadingModel: \"Phong\"\n"
         " Properties70:  {\n" +
         properties + " }\n}\n";
}

std::string fbxTexture(int id, const std::string &file,
                       const std::string &properties = {}) {
  return "Texture: " + std::to_string(id) +
         ", \"Texture::T\", \"\" {\n RelativeFilename: \"" + file +
         "\"\n Properties70:  {\n" + properties + " }\n}\n";
}

std::string fbxLink(int texture, int material, const std::string &property) {
  return "C: \"OP\"," + std::to_string(texture) + "," +
         std::to_string(material) + ", \"" + property + "\"\n";
}

} // namespace

// Where on the picture a corner of the surface is, up counted from the bottom
// as the file does, against what the numbers there come to.
TEST(PhModelMaterialImport, FbxTexturesLieAsTheFileSays) {
  ModelFixture fixture;
  if (fixture.writePng("a.png").empty())
    GTEST_SKIP() << "no PNG encoder available";
  const std::string twice = fbxProperty("Scaling", "2,3,1");
  const std::string moved = fbxProperty("Translation", "0.25,0.5,0");
  const std::string turned = fbxProperty("Rotation", "0,0,30");
  const std::string even = fbxProperty("Scaling", "2,2,1");
  const std::string objects =
      fbxPhong(30, "") + fbxPhong(31, "") + fbxPhong(32, "") +
      fbxPhong(33, "") + fbxPhong(34, "") +
      fbxTexture(40, "a.png", twice + moved) +
      fbxTexture(41, "a.png", even + moved + turned) + fbxTexture(42, "a.png") +
      fbxTexture(43, "a.png", fbxProperty("Scaling", "0,0,0")) +
      fbxTexture(44, "a.png", fbxProperty("Scaling", "-1,1,1"));
  const std::string connections =
      fbxLink(40, 30, "DiffuseColor") + fbxLink(40, 30, "EmissiveColor") +
      fbxLink(42, 30, "NormalMap") + fbxLink(41, 31, "DiffuseColor") +
      fbxLink(42, 32, "DiffuseColor") + fbxLink(43, 33, "DiffuseColor") +
      fbxLink(44, 34, "DiffuseColor");
  const auto expectAt = [](const PhUvPlacement &placement, double u, double v,
                           double x, double y) {
    const PhVector2f at = placement.at(
        PhVector2f(static_cast<float>(u), static_cast<float>(1.0 - v)));
    EXPECT_NEAR(at.x(), x, 1e-5) << u << ", " << v;
    EXPECT_NEAR(1.0 - at.y(), y, 1e-5) << u << ", " << v;
  };
  const double c = std::sqrt(3.0) / 2.0, s = 0.5; // of 30 degrees
  for (const bool isBlender : {false, true}) {
    SCOPED_TRACE(isBlender);
    Ph3dDecodeResult result;
    ASSERT_TRUE(
        decode(fixture.write("m.fbx",
                             fbxBy(isBlender ? "Blender (stable FBX IO) - 4.0.2"
                                             : "Somebody Else",
                                   "", objects, connections)),
               "fbx", result));
    ASSERT_EQ(result.materials.size(), 5u);
    const auto &most = result.materials[0];
    EXPECT_FLOAT_EQ(most.placement.scale.x(), 2.0f) << "there twice";
    EXPECT_FLOAT_EQ(most.placement.scale.y(), 3.0f);
    EXPECT_EQ(most.mapPlacements, (std::vector<PhMapPlacement>{
                                      {PhPbrMap::Normal, PhUvPlacement()}}));
    for (const auto &[u, v] : {std::pair{0.0, 0.0}, {1.0, 0.0}, {0.3, 0.8}}) {
      // Blender's is moved before it is made smaller and turned.
      if (isBlender) {
        const double x = u - 0.25, y = v - 0.5;
        expectAt(most.placement, u, v, 2.0 * x, 3.0 * y);
        expectAt(result.materials[1].placement, u, v, 2.0 * (c * x - s * y),
                 2.0 * (s * x + c * y));
      } else {
        expectAt(most.placement, u, v, 2.0 * u + 0.25, 3.0 * v + 0.5);
        expectAt(result.materials[1].placement, u, v,
                 2.0 * (c * u - s * v) + 0.25, 2.0 * (s * u + c * v) + 0.5);
      }
      expectAt(result.materials[4].placement, u, v, -u, v);
    }
    EXPECT_NEAR(result.materials[1].placement.rotation, 30.0f, 1e-4f);
    EXPECT_EQ(result.materials[2].placement, PhUvPlacement());
    EXPECT_EQ(result.materials[3].placement, PhUvPlacement()) << "no such one";
    EXPECT_FLOAT_EQ(result.materials[4].placement.rotation, 0.0f);
  }
}

TEST(PhModelMaterialImport, FbxOpacityIsWhatTheMaterialSays) {
  ModelFixture fixture;
  const auto see = [](const std::string &color, const std::string &factor) {
    return fbxProperty("TransparentColor", color) +
           fbxProperty("TransparencyFactor", factor);
  };
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(
      fixture.write(
          "m.fbx",
          fbxBy("FBX SDK", "Maya",
                fbxPhong(30, see("0.4,0.5,0.6", "1") +
                                 fbxProperty("Opacity", "0.5")) +
                    fbxPhong(31, see("0.5,0.5,0.5", "0.5")) +
                    fbxPhong(32, see("1,1,1", "0")) +
                    fbxPhong(33, see("0,0,0", "1")) +
                    fbxPhong(34, fbxProperty("TransparentColor", "1,1,1")),
                "")),
      "fbx", result));
  ASSERT_EQ(result.materials.size(), 5u);
  EXPECT_FLOAT_EQ(result.materials[0].baseColor.a, 0.5f);
  EXPECT_TRUE(result.materials[0].transparent);
  EXPECT_FLOAT_EQ(result.materials[1].baseColor.a, 0.75f);
  EXPECT_TRUE(result.materials[1].transparent);
  for (const int index : {2, 3, 4}) {
    EXPECT_FLOAT_EQ(result.materials[index].baseColor.a, 1.0f) << index;
    EXPECT_FALSE(result.materials[index].transparent) << index;
  }
}

// It is put into the colour's, whose alpha is what is read.
TEST(PhModelMaterialImport, FbxOpacityFromAnImageOfItsOwn) {
  ModelFixture fixture;
  if (fixture.writePng("red.png").empty() ||
      fixture.writeGreyPng("grey.png", 64).empty() ||
      fixture.writePng("alpha.png", {1.0f, 1.0f, 1.0f, 0.4f}).empty())
    GTEST_SKIP() << "no PNG encoder available";
  const std::string objects =
      fbxPhong(30, fbxProperty("DiffuseColor", "0.2,0.4,0.6")) +
      fbxPhong(31, "") + fbxPhong(32, "") + fbxPhong(33, "") +
      fbxTexture(40, "red.png") + fbxTexture(41, "grey.png") +
      fbxTexture(42, "alpha.png") + fbxTexture(43, "gone.png");
  const struct {
    const char *creator, *application, *property;
    int grey; // what of 255 there is of it, by the grey one
  } kinds[] = {
      {"FBX SDK", "3ds Max", "TransparentColor", 64},
      {"FBX SDK", "Maya", "TransparentColor", 191},
      {"Blender (stable FBX IO) - 4.0.2", "", "TransparencyFactor", 64}};
  for (const auto &kind : kinds) {
    SCOPED_TRACE(std::string(kind.creator) + kind.application);
    const auto link = [&](int texture, int material) {
      return fbxLink(texture, material, kind.property);
    };
    Ph3dDecodeResult result;
    ASSERT_TRUE(decode(
        fixture.write("m.fbx",
                      fbxBy(kind.creator, kind.application, objects,
                            link(41, 30) + fbxLink(40, 31, "DiffuseColor") +
                                link(41, 31) + fbxLink(40, 32, "DiffuseColor") +
                                link(42, 32) + fbxLink(40, 33, "DiffuseColor") +
                                link(43, 33))),
        "fbx", result));
    ASSERT_EQ(result.materials.size(), 4u);
    const auto pixel = [&](int index) {
      const int map = result.materials[index].baseColorMap;
      EXPECT_GE(map, 0) << index;
      const Ph3dDecodeTexture &texture =
          result.textures.at(static_cast<size_t>(std::max(map, 0)));
      EXPECT_EQ(texture.channels, 4) << index;
      const uint8_t *data = texture.data.data();
      return std::vector<int>(data, data + texture.channels);
    };
    EXPECT_EQ(pixel(0), (std::vector<int>{255, 255, 255, kind.grey}));
    EXPECT_FLOAT_EQ(result.materials[0].baseColor.b, 0.6f) << "its number";
    EXPECT_EQ(pixel(1), (std::vector<int>{255, 0, 0, kind.grey}));
    EXPECT_EQ(pixel(2), (std::vector<int>{255, 0, 0, 102})) << "its alpha";
    for (const int index : {0, 1, 2}) {
      EXPECT_TRUE(result.materials[index].transparent) << index;
      EXPECT_FLOAT_EQ(result.materials[index].baseColor.a, 1.0f) << index;
    }
    EXPECT_FALSE(result.materials[3].transparent) << "its file is not there";
  }
}

TEST(PhModelMaterialImport, ObjTexturesLieAndAreSeenThroughAsSaid) {
  ModelFixture fixture;
  if (fixture.writePng("red.png").empty() ||
      fixture.writeGreyPng("grey.png", 64).empty())
    GTEST_SKIP() << "no PNG encoder available";
  fixture.write("leaf.mtl", R"(newmtl Leaf
Kd 1 1 1
d 0.5
map_Kd -s 2 3 1 -o 0.25 0.5 0 red.png
map_d -s 2 3 1 -o 0.25 0.5 0 grey.png
)");
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(fixture.write("leaf.obj", R"(mtllib leaf.mtl
v 0 0 0
v 1 0 0
v 0 1 0
usemtl Leaf
f 1 2 3
)"),
                     "obj", result));
  ASSERT_EQ(result.materials.size(), 1u);
  const auto &leaf = result.materials[0];
  EXPECT_EQ(leaf.placement, (PhUvPlacement{{2.0f, 3.0f}, {0.25f, -2.5f}}));
  EXPECT_TRUE(leaf.mapPlacements.empty());
  EXPECT_TRUE(leaf.transparent);
  EXPECT_FLOAT_EQ(leaf.baseColor.a, 0.5f) << "times its texture";
  ASSERT_GE(leaf.baseColorMap, 0);
  EXPECT_EQ(result.textures[leaf.baseColorMap].data.data()[3], 64);
}

// A model and its textures are often taken to another computer together. The
// full path the model holds is of the one it was made on. Sometimes they are
// all put in one folder, whatever folders they were in.
TEST(PhModelMaterialImport, FbxTexturesAreFoundBesideTheModel) {
  ModelFixture fixture;
  std::filesystem::create_directories(fixture.dir() / "maps");
  std::filesystem::create_directories(fixture.dir() / "elsewhere");
  const std::string elsewhere =
      fixture.writePng("elsewhere/a.png", {0.0f, 0.0f, 1.0f, 1.0f});
  if (elsewhere.empty() || fixture.writePng("maps/a.png").empty() ||
      fixture.writePng("a.png", {0.0f, 1.0f, 0.0f, 1.0f}).empty())
    GTEST_SKIP() << "no PNG encoder available";
  const auto textured = [](int id, const std::string &full,
                           const std::string &relative) {
    const std::string material = std::to_string(id);
    const std::string texture = std::to_string(id + 100);
    return std::pair{
        "Material: " + material + ", \"Material::M" + material +
            "\", \"\" {\n}\nTexture: " + texture + ", \"Texture::T" + texture +
            "\", \"\" {\n FileName: \"" + full + "\"\n RelativeFilename: \"" +
            relative + "\"\n}\n",
        "C: \"OP\"," + texture + "," + material + ", \"DiffuseColor\"\n"};
  };
  const std::string gone = R"(D:\Work\maps\a.png)";
  const std::pair<std::string, std::string> all[] = {
      textured(30, gone, R"(maps\a.png)"),
      textured(31, elsewhere, R"(maps\a.png)"),
      textured(32, elsewhere, R"(gone\a.png)"),
      textured(33, gone, R"(gone\a.png)"),
      textured(34, gone, ""),
      textured(35, R"(D:\Work\maps\b.png)", R"(gone\b.png)"),
  };
  std::string objects, connections;
  for (const auto &[object, connection] : all) {
    objects += object;
    connections += connection;
  }
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(fixture.write("beside.fbx", R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
 FBXHeaderVersion: 1003
 FBXVersion: 7400
}
Objects:  {
)" + objects + "}\nConnections:  {\n" + connections + "}\n"),
                     "fbx", result));
  ASSERT_EQ(result.materials.size(), 6u);
  // Red, green and blue, one after another, or -1 where there is no texture.
  const auto colour = [&](int material) {
    const int map = result.materials[material].baseColorMap;
    if (map < 0)
      return -1;
    const uint8_t *data = result.textures[map].data.data();
    return data[0] << 16 | data[1] << 8 | data[2];
  };
  EXPECT_EQ(colour(0), 0xff0000);
  EXPECT_EQ(colour(1), 0xff0000);
  EXPECT_EQ(colour(2), 0x0000ff);
  EXPECT_EQ(colour(3), 0x00ff00);
  EXPECT_EQ(colour(4), 0x00ff00);
  EXPECT_EQ(colour(5), -1);
}

TEST(PhModelMaterialImport, ObjRoughnessAndMetalnessTexturesBecomeOne) {
  ModelFixture fixture;
  if (fixture.writeGreyPng("rough.png", 90).empty() ||
      fixture.writeGreyPng("metal.png", 200).empty())
    GTEST_SKIP() << "no PNG encoder available";
  fixture.write("rough.mtl", R"(newmtl Both
Ns 25
Pm 0.5
map_Pr rough.png
map_Pm metal.png
newmtl Number
Pr 0.4
map_Pr rough.png
newmtl Old
Ns 25
map_Ns rough.png
)");
  const std::string path = fixture.write("rough.obj", R"(mtllib rough.mtl
v 0 0 0
v 1 0 0
v 1 1 0
usemtl Both
f 1 2 3
usemtl Number
f 1 2 3
usemtl Old
f 1 2 3
)");
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "obj", result));
  ASSERT_EQ(result.materials.size(), 3u);
  const auto &both = result.materials[0];
  EXPECT_FLOAT_EQ(both.specularRoughness, 1.0f);
  EXPECT_FLOAT_EQ(both.baseMetalness, 0.5f);
  ASSERT_GE(both.metalnessRoughnessMap, 0);
  const auto &map = result.textures[both.metalnessRoughnessMap];
  ASSERT_EQ(map.channels, 3);
  EXPECT_EQ(map.data.data()[1], 90);
  EXPECT_EQ(map.data.data()[2], 200);
  EXPECT_FLOAT_EQ(result.materials[1].specularRoughness, 0.4f);
  EXPECT_FLOAT_EQ(result.materials[1].baseMetalness, 0.0f);
  EXPECT_GE(result.materials[1].metalnessRoughnessMap, 0);
  EXPECT_FLOAT_EQ(result.materials[2].specularRoughness, 0.5f);
  EXPECT_EQ(result.materials[2].metalnessRoughnessMap, -1);
}

// Cloth and brushed metal, which other programs have a texture for each number
// of: 3ds Max's OpenPBR and Physical Material.
TEST(PhModelMaterialImport, FbxClothAndBrushedMetalTexturesReachTheMaterial) {
  ModelFixture fixture;
  if (fixture.writePng("a.png").empty() ||
      fixture.writeGreyPng("grey.png", 55).empty() ||
      fixture.writeGreyPng("quarter.png", 64).empty())
    GTEST_SKIP() << "no PNG encoder available";
  const auto material = [](int id, const std::string &name, int a, int b,
                           const std::string &numbers) {
    return "Material: " + std::to_string(id) + ", \"Material::" + name +
           "\", \"\" {\n Properties70:  {\n"
           "  P: \"3dsMax|ClassIDa\", \"int\", \"Integer\", \"\"," +
           std::to_string(a) +
           "\n  P: \"3dsMax|ClassIDb\", \"int\", \"Integer\", \"\"," +
           std::to_string(b) + "\n" + numbers + " }\n}\n";
  };
  const auto number = [](const std::string &name, const std::string &value) {
    return "  P: \"3dsMax|Parameters|" + name + "\", \"Float\", \"\", \"A\"," +
           value + "\n";
  };
  const auto texture = [](int id, const std::string &file) {
    return "Texture: " + std::to_string(id) + ", \"Texture::" + file +
           "\", \"\" {\n RelativeFilename: \"" + file + "\"\n}\n";
  };
  const auto put = [](int child, int parent, const std::string &on) {
    return "C: \"OP\"," + std::to_string(child) + "," + std::to_string(parent) +
           ", \"3dsMax|Parameters|" + on + "\"\n";
  };
  const std::string path = fixture.write(
      "cloth.fbx",
      R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
 FBXHeaderVersion: 1003
 FBXVersion: 7400
}
Objects:  {
)" + material(30, "Cloth", -246079949, 939201335, number("fuzz_weight", "0")) +
          material(31, "Brushed", 1030429932, -559038463,
                   number("anisotropy", "0") + number("aniso_angle", "0.5")) +
          material(32, "Same", 1030429932, -559038463, "") +
          material(33, "Film", -246079949, 939201335,
                   number("thin_film_weight", "0.5") +
                       number("thin_film_thickness", "0.3") +
                       number("thin_film_ior", "1.6") +
                       number("coat_darkening", "0.25")) +
          texture(40, "a.png") + texture(41, "grey.png") +
          texture(42, "quarter.png") + "}\nConnections:  {\n" +
          put(41, 30, "fuzz_weight_map") + put(40, 30, "fuzz_color_map") +
          put(41, 30, "fuzz_roughness_map") + put(41, 31, "anisotropy_map") +
          put(42, 31, "aniso_angle_map") + put(41, 32, "anisotropy_map") +
          put(42, 32, "aniso_angle_map") + "}\n");
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "fbx", result));
  ASSERT_EQ(result.materials.size(), 4u);
  EXPECT_FLOAT_EQ(result.materials[3].thinFilmWeight, 0.5f);
  EXPECT_FLOAT_EQ(result.materials[3].thinFilmThickness, 0.3f);
  EXPECT_FLOAT_EQ(result.materials[3].thinFilmIor, 1.6f);
  // OpenPBR's, which is 1 where nobody says; the Physical Material has none.
  EXPECT_FLOAT_EQ(result.materials[3].coatDarkening, 0.25f);
  EXPECT_FLOAT_EQ(result.materials[0].coatDarkening, 1.0f);
  EXPECT_FLOAT_EQ(result.materials[1].coatDarkening, 0.0f);
  EXPECT_FLOAT_EQ(result.materials[0].thinFilmWeight, 0.0f);
  const auto pixel = [&](int map, int channel) {
    return static_cast<int>(result.textures.at(map).data.data()[channel]);
  };
  // Red, and as much of it as 55 of 255 is in a picture of a colour.
  const auto &cloth = result.materials[0];
  EXPECT_FLOAT_EQ(cloth.fuzzWeight, 1.0f);
  EXPECT_FLOAT_EQ(cloth.fuzzColor.g, 1.0f);
  ASSERT_GE(cloth.fuzzColorMap, 0);
  EXPECT_NEAR(pixel(cloth.fuzzColorMap, 0), 127, 1);
  EXPECT_EQ(pixel(cloth.fuzzColorMap, 1), 0);
  EXPECT_FLOAT_EQ(cloth.fuzzRoughness, 1.0f);
  ASSERT_GE(cloth.fuzzRoughnessMap, 0);
  ASSERT_EQ(result.textures[cloth.fuzzRoughnessMap].channels, 4);
  EXPECT_EQ(pixel(cloth.fuzzRoughnessMap, 3), 55);

  // A quarter turn clockwise.
  const auto &brushed = result.materials[1];
  EXPECT_FLOAT_EQ(brushed.specularRoughnessAnisotropy, 1.0f);
  EXPECT_FLOAT_EQ(brushed.geometryTangentRotation, 0.0f);
  ASSERT_GE(brushed.specularRoughnessAnisotropyMap, 0);
  EXPECT_NEAR(pixel(brushed.specularRoughnessAnisotropyMap, 0), 128, 2);
  EXPECT_NEAR(pixel(brushed.specularRoughnessAnisotropyMap, 1), 0, 1);
  EXPECT_EQ(pixel(brushed.specularRoughnessAnisotropyMap, 2), 55);
  EXPECT_EQ(result.materials[2].specularRoughnessAnisotropyMap,
            brushed.specularRoughnessAnisotropyMap)
      << "made once";
}

// An OBJ has only a colour for its cloth, which says how much there is, too.
TEST(PhModelMaterialImport, ObjClothReachesTheMaterial) {
  ModelFixture fixture;
  if (fixture.writePng("a.png").empty())
    GTEST_SKIP() << "no PNG encoder available";
  fixture.write("cloth.mtl", R"(newmtl Number
Ps 0.4 0.2 0.0
newmtl Texture
map_Ps a.png
newmtl None
Kd 1 1 1
)");
  const std::string path = fixture.write("cloth.obj", R"(mtllib cloth.mtl
v 0 0 0
v 1 0 0
v 1 1 0
usemtl Number
f 1 2 3
usemtl Texture
f 1 2 3
usemtl None
f 1 2 3
)");
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "obj", result));
  ASSERT_EQ(result.materials.size(), 3u);
  EXPECT_FLOAT_EQ(result.materials[0].fuzzWeight, 0.4f);
  EXPECT_FLOAT_EQ(result.materials[0].fuzzColor.r, 1.0f);
  EXPECT_FLOAT_EQ(result.materials[0].fuzzColor.g, 0.5f);
  EXPECT_FLOAT_EQ(result.materials[1].fuzzWeight, 1.0f);
  EXPECT_FLOAT_EQ(result.materials[1].fuzzColor.r, 1.0f);
  EXPECT_GE(result.materials[1].fuzzColorMap, 0);
  EXPECT_FLOAT_EQ(result.materials[2].fuzzWeight, 0.0f);
  EXPECT_EQ(result.materials[2].fuzzColorMap, -1);
}

// An OBJ's number multiplies its texture.
TEST(PhModelMaterialImport, ObjCoatTexturesReachTheMaterial) {
  ModelFixture fixture;
  if (fixture.writePng("a.png").empty() ||
      fixture.writeGreyPng("grey.png", 90).empty())
    GTEST_SKIP() << "no PNG encoder available";
  fixture.write("coat.mtl", R"(newmtl Paint
Kd 1.0 0.0 0.0
Pc 0.5
map_Pc a.png
map_Pcr grey.png
)");
  const std::string path = fixture.write("coat.obj", R"(mtllib coat.mtl
v 0 0 0
v 1 0 0
v 1 1 0
usemtl Paint
f 1 2 3
)");
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, "obj", result));
  ASSERT_EQ(result.materials.size(), 1u);
  const auto &paint = result.materials[0];
  EXPECT_FLOAT_EQ(paint.coatWeight, 0.5f);
  EXPECT_FLOAT_EQ(paint.coatRoughness, 1.0f);
  ASSERT_GE(paint.coatWeightMap, 0);
  ASSERT_GE(paint.coatRoughnessMap, 0);
  EXPECT_NE(paint.coatWeightMap, paint.coatRoughnessMap);
  EXPECT_EQ(result.textures[paint.coatRoughnessMap].channels, 3);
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
  mesh.reset();
  texture.reset();
  material.reset();
  model.reset();
  engine.finalize();
}
