#include "PhUsdCodec.hpp"
#include "PhUsdTestFiles.hpp"

#include <cmath>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// Materials said with MaterialX's nodes inside a USD file.

namespace {

// A square bound to a material of these shaders, "Mtlx" its MaterialX surface.
Ph3dDecodeResult read(PhUsdTestFiles &files, const std::string &shaders,
                      const std::string &more = {}) {
  const std::string path = files.usda("a.usda", R"((
    metersPerUnit = 1
    upAxis = "Y"
)
def Mesh "Square" (
    prepend apiSchemas = ["MaterialBindingAPI"]
)
{
    uniform token subdivisionScheme = "none"
    point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)]
    int[] faceVertexCounts = [4]
    int[] faceVertexIndices = [0, 1, 2, 3]
    texCoord2f[] primvars:st = [(0, 0), (1, 0), (1, 1), (0, 1)] (
        interpolation = "vertex"
    )
    texCoord2f[] primvars:st1 = [(5, 5), (6, 5), (6, 6), (5, 6)] (
        interpolation = "vertex"
    )
    rel material:binding = </Paint>
}
def Material "Paint"
{
    token outputs:mtlx:surface.connect = </Paint/Mtlx.outputs:out>
)" + more + shaders + "}\n");
  Ph3dDecodeResult result;
  EXPECT_TRUE(PhUsdCodec().decode(path, result));
  EXPECT_EQ(result.materials.size(), 1u);
  result.materials.resize(1);
  return result;
}

std::string shader(const std::string &name, const std::string &id,
                   const std::string &inputs) {
  return "    def Shader \"" + name +
         "\"\n    {\n        uniform token info:id = \"" + id + "\"\n" +
         inputs +
         "\n        token outputs:out\n        float outputs:outr\n"
         "        float outputs:outg\n        float outputs:outb\n"
         "        float outputs:outa\n        color3f outputs:outcolor\n"
         "    }\n";
}

std::string from(const std::string &type, const std::string &input,
                 const std::string &node, const std::string &output = "out") {
  return "        " + type + " inputs:" + input + ".connect = </Paint/" + node +
         ".outputs:" + output + ">\n";
}

std::string file(const std::string &path, const std::string &space = {}) {
  return "        asset inputs:file = @" + path + "@" +
         (space.empty() ? "" : " (colorSpace = \"" + space + "\")") + "\n";
}

const std::string kOpenPbr = "ND_open_pbr_surface_surfaceshader";
const std::string kStandard = "ND_standard_surface_surfaceshader";

} // namespace

TEST(PhUsdMaterialX, ReadsAnOpenPbrSurface) {
  PhUsdTestFiles files;
  const auto result = read(files, shader("Mtlx", kOpenPbr, R"(
        float inputs:base_weight = 0.5
        color3f inputs:base_color = (0.2, 0.4, 0.6)
        float inputs:base_metalness = 0.25
        float inputs:base_diffuse_roughness = 0.1
        float inputs:specular_weight = 0.9
        color3f inputs:specular_color = (1, 0.5, 1)
        float inputs:specular_ior = 1.4
        float inputs:coat_weight = 0.7
        float inputs:coat_roughness = 0.2
        float inputs:fuzz_weight = 0.6
        color3f inputs:fuzz_color = (1, 0.5, 0.25)
        float inputs:fuzz_roughness = 0.4
        float inputs:specular_roughness_anisotropy = 0.3
        color3f inputs:emission_color = (1, 0.5, 0)
        float inputs:emission_luminance = 3
        float inputs:geometry_opacity = 0.75
        bool inputs:geometry_thin_walled = 1
        float inputs:transmission_weight = 0.35
        color3f inputs:transmission_color = (0.9, 0.8, 0.7)
        float inputs:transmission_depth = 2
        float inputs:transmission_dispersion_scale = 0.6
        float inputs:transmission_dispersion_abbe_number = 30
        float inputs:subsurface_weight = 0.45
        color3f inputs:subsurface_color = (0.3, 0.6, 0.1)
        float inputs:subsurface_scatter_anisotropy = 0.5
)"));
  const auto &material = result.materials[0];
  EXPECT_FLOAT_EQ(material.baseColor.r, 0.1f);
  EXPECT_FLOAT_EQ(material.baseColor.b, 0.3f);
  EXPECT_FLOAT_EQ(material.baseColor.a, 0.75f);
  EXPECT_TRUE(material.transparent);
  EXPECT_TRUE(material.doubleSided);
  EXPECT_FLOAT_EQ(material.baseMetalness, 0.25f);
  EXPECT_FLOAT_EQ(material.baseDiffuseRoughness, 0.1f);
  EXPECT_FLOAT_EQ(material.specularRoughness, 0.3f) << "the definition's own";
  EXPECT_FLOAT_EQ(material.specularWeight, 0.9f);
  EXPECT_FLOAT_EQ(material.specularColor.g, 0.5f);
  EXPECT_FLOAT_EQ(material.specularIor, 1.4f);
  EXPECT_FLOAT_EQ(material.coatWeight, 0.7f);
  EXPECT_FLOAT_EQ(material.coatRoughness, 0.2f);
  EXPECT_FLOAT_EQ(material.coatIor, 1.6f);
  EXPECT_FLOAT_EQ(material.coatDarkening, 1.0f) << "the definition's own";
  EXPECT_FLOAT_EQ(material.fuzzWeight, 0.6f);
  EXPECT_FLOAT_EQ(material.fuzzColor.b, 0.25f);
  EXPECT_FLOAT_EQ(material.fuzzRoughness, 0.4f);
  EXPECT_FLOAT_EQ(material.specularRoughnessAnisotropy, 0.3f);
  EXPECT_FLOAT_EQ(material.emissionColor.g, 0.5f);
  EXPECT_FLOAT_EQ(material.emissionLuminance, 3.0f);
  EXPECT_TRUE(material.geometryThinWalled);
  EXPECT_FLOAT_EQ(material.transmissionWeight, 0.35f);
  EXPECT_FLOAT_EQ(material.transmissionColor.g, 0.8f);
  EXPECT_FLOAT_EQ(material.transmissionDispersionScale, 0.6f);
  EXPECT_FLOAT_EQ(material.transmissionDispersionAbbeNumber, 30.0f);
  EXPECT_FLOAT_EQ(material.subsurfaceWeight, 0.45f);
  EXPECT_FLOAT_EQ(material.subsurfaceColor.g, 0.6f);
  EXPECT_FLOAT_EQ(material.subsurfaceRadiusScale.b, 0.25f)
      << "the definition's own";
  EXPECT_FLOAT_EQ(material.subsurfaceScatterAnisotropy, 0.5f);
  // In the stage's units, of which both are.
  EXPECT_FLOAT_EQ(material.transmissionDepth, material.subsurfaceRadius * 2.0f);
}

TEST(PhUsdMaterialX, TakesOcclusionFromThePreviewSurfaceBesideIt) {
  PhUsdTestFiles files;
  const std::string preview =
      "    token outputs:surface.connect = </Paint/Preview.outputs:out>\n";
  const std::string beside = shader("Preview", "UsdPreviewSurface", R"(
        float inputs:occlusion = 0.25
        float inputs:roughness = 0.9
)");
  const auto open =
      read(files, shader("Mtlx", kOpenPbr, "") + beside, preview).materials[0];
  EXPECT_FLOAT_EQ(open.geometryOcclusion, 0.25f);
  EXPECT_FLOAT_EQ(open.specularRoughness, 0.3f) << "but nothing else";
  // This one has its own, said or not.
  const auto gltf =
      read(files, shader("Mtlx", "ND_gltf_pbr_surfaceshader", "") + beside,
           preview)
          .materials[0];
  EXPECT_FLOAT_EQ(gltf.geometryOcclusion, 1.0f);
}

TEST(PhUsdMaterialX, ReadsAnOpenPbrSurfaceThatIsCutOutAndTurned) {
  PhUsdTestFiles files;
  const auto made =
      read(files,
           shader("Mtlx", kOpenPbr,
                  "        float inputs:specular_roughness_anisotropy = 0.5\n" +
                      from("float", "geometry_opacity", "Step") +
                      from("float3", "geometry_tangent", "Turned")) +
               shader("Step", "ND_ifgreatereq_float", R"(
        float inputs:value1 = 0.7
        float inputs:value2 = 0.4
        float inputs:in1 = 1
        float inputs:in2 = 0
)") +
               shader("Turned", "ND_rotate3d_vector3",
                      "        float inputs:amount = -25\n" +
                          from("float3", "in", "Tangent") +
                          from("float3", "axis", "Normal")) +
               shader("Tangent", "ND_tangent_vector3", "") +
               shader("Normal", "ND_normal_vector3", ""))
          .materials[0];
  EXPECT_FLOAT_EQ(made.alphaCutoff, 0.4f);
  EXPECT_FLOAT_EQ(made.baseColor.a, 0.7f);
  EXPECT_FALSE(made.transparent);
  EXPECT_FLOAT_EQ(made.specularRoughnessAnisotropy, 0.5f);
  EXPECT_FLOAT_EQ(made.geometryTangentRotation, 25.0f);
}

TEST(PhUsdMaterialX, KnowsEachSurfacesOwnDefaults) {
  PhUsdTestFiles files;
  const auto open = read(files, shader("Mtlx", kOpenPbr, "")).materials[0];
  EXPECT_FLOAT_EQ(open.baseColor.r, 0.8f);
  EXPECT_FLOAT_EQ(open.emissionLuminance, 0.0f);
  EXPECT_FALSE(open.transparent);
  const auto standard = read(files, shader("Mtlx", kStandard, R"(
        float inputs:emission = 2
)"))
                            .materials[0];
  EXPECT_FLOAT_EQ(standard.baseColor.r, 0.8f);
  EXPECT_FLOAT_EQ(standard.specularRoughness, 0.2f);
  EXPECT_FLOAT_EQ(standard.emissionLuminance, 2.0f);
  const auto gltf = read(files, shader("Mtlx", "ND_gltf_pbr_surfaceshader", R"(
        float inputs:alpha = 0.5
        int inputs:alpha_mode = 1
        float inputs:alpha_cutoff = 0.4
)"))
                        .materials[0];
  EXPECT_FLOAT_EQ(gltf.baseMetalness, 1.0f);
  EXPECT_FLOAT_EQ(gltf.specularRoughness, 1.0f);
  EXPECT_FLOAT_EQ(gltf.alphaCutoff, 0.4f);
  EXPECT_FALSE(gltf.transparent);
  const auto preview =
      read(files, shader("Mtlx", "ND_UsdPreviewSurface_surfaceshader", R"(
        color3f inputs:diffuseColor = (0.1, 0.2, 0.3)
)"))
          .materials[0];
  EXPECT_FLOAT_EQ(preview.baseColor.b, 0.3f);
  EXPECT_FLOAT_EQ(preview.specularRoughness, 0.5f);
}

// OpenPBR has a film's thickness in micrometres, the others in nanometres; one
// has no weight for it.
TEST(PhUsdMaterialX, FilmsAndTintedCoatsOfEverySurface) {
  PhUsdTestFiles files;
  const auto check = [](const Ph3dDecodeMaterial &material, float weight,
                        float thickness, float ior) {
    EXPECT_FLOAT_EQ(material.thinFilmWeight, weight);
    EXPECT_FLOAT_EQ(material.thinFilmThickness, thickness);
    EXPECT_FLOAT_EQ(material.thinFilmIor, ior);
  };
  const auto open = read(files, shader("Mtlx", kOpenPbr, R"(
        float inputs:coat_weight = 1
        color3f inputs:coat_color = (0.9, 0.5, 0.1)
        float inputs:thin_film_weight = 0.75
        float inputs:thin_film_thickness = 0.3
)"))
                        .materials[0];
  check(open, 0.75f, 0.3f, 1.4f);
  EXPECT_FLOAT_EQ(open.coatColor.g, 0.5f);
  EXPECT_FLOAT_EQ(open.coatDarkening, 1.0f) << "the definition's own";
  const auto standard = read(files, shader("Mtlx", kStandard, R"(
        float inputs:coat = 1
        color3f inputs:coat_color = (0.9, 0.5, 0.1)
        float inputs:thin_film_thickness = 550
        float inputs:coat_roughness = 0.4
        float inputs:coat_anisotropy = 0.75
        float inputs:coat_rotation = 0.25
)"))
                            .materials[0];
  check(standard, 1.0f, 0.55f, 1.5f);
  EXPECT_FLOAT_EQ(standard.coatColor.b, 0.1f);
  EXPECT_FLOAT_EQ(standard.coatDarkening, 0.0f);
  EXPECT_NEAR(standard.coatRoughnessAnisotropy, 0.75f, 1e-4f);
  EXPECT_FLOAT_EQ(standard.geometryCoatTangentRotation, -90.0f);
  EXPECT_FLOAT_EQ(
      read(files, shader("Mtlx", kStandard, "")).materials[0].thinFilmWeight,
      0.0f);
  const auto gltf = read(files, shader("Mtlx", "ND_gltf_pbr_surfaceshader", R"(
        float inputs:iridescence = 0.5
        float inputs:iridescence_thickness = 250
)"))
                        .materials[0];
  check(gltf, 0.5f, 0.25f, 1.3f);
}

// Each says how light goes along a surface and across it in its own way, and
// how much its fibres send.
TEST(PhUsdMaterialX, ClothAndBrushedMetalOfEverySurface) {
  PhUsdTestFiles files;
  const auto check = [](const Ph3dDecodeMaterial &material, float along,
                        float across) {
    const float less = 1.0f - material.specularRoughnessAnisotropy;
    const float square =
        material.specularRoughness * material.specularRoughness;
    EXPECT_NEAR(less, across / along, 1e-4f);
    EXPECT_NEAR(square * std::sqrt(2.0f / (1.0f + less * less)), along, 1e-4f);
  };
  const auto standard = read(files, shader("Mtlx", kStandard, R"(
        float inputs:specular_roughness = 0.4
        float inputs:specular_anisotropy = 0.75
        float inputs:specular_rotation = 0.25
        float inputs:sheen = 0.5
        color3f inputs:sheen_color = (0.2, 0.4, 0.6)
)"))
                            .materials[0];
  check(standard, 0.32f, 0.08f);
  EXPECT_FLOAT_EQ(standard.geometryTangentRotation, -90.0f);
  EXPECT_FLOAT_EQ(standard.fuzzWeight, 0.5f);
  EXPECT_FLOAT_EQ(standard.fuzzColor.g, 0.4f);
  EXPECT_FLOAT_EQ(standard.fuzzRoughness, 0.3f) << "the definition's own";
  const auto gltf = read(files, shader("Mtlx", "ND_gltf_pbr_surfaceshader", R"(
        float inputs:roughness = 0.4
        float inputs:anisotropy_strength = 0.5
        color3f inputs:sheen_color = (0.8, 0.4, 0)
        float inputs:sheen_roughness = 0.6
)"))
                        .materials[0];
  check(gltf, 0.37f, 0.16f);
  EXPECT_FLOAT_EQ(gltf.fuzzWeight, 0.8f);
  EXPECT_FLOAT_EQ(gltf.fuzzColor.g, 0.5f);
  EXPECT_FLOAT_EQ(gltf.fuzzRoughness, 0.6f);
}

// How much of the fibres there is and their colour are one picture here, and
// how rough they are is in an alpha.
TEST(PhUsdMaterialX, PutsClothTogether) {
  PhUsdTestFiles files;
  files.png("color.png", {200, 100, 50});
  files.png("much.png", {55});
  const std::string nodes =
      shader("Color", "ND_image_color3", file("color.png", "srgb_texture")) +
      shader("Much", "ND_image_float", file("much.png"));
  const auto of = [&](const std::string &id, const std::string &inputs) {
    return read(files, shader("Mtlx", id, inputs) + nodes);
  };
  const auto pixel = [](const Ph3dDecodeResult &result, int map) {
    const auto &texture = result.textures.at(map);
    return std::vector<int>(texture.data.data(),
                            texture.data.data() + texture.channels);
  };
  const auto both = of(kStandard, from("float", "sheen", "Much") +
                                      from("color3f", "sheen_color", "Color") +
                                      from("float", "sheen_roughness", "Much"));
  const auto &cloth = both.materials[0];
  EXPECT_FLOAT_EQ(cloth.fuzzWeight, 1.0f);
  EXPECT_FLOAT_EQ(cloth.fuzzRoughness, 1.0f);
  ASSERT_GE(cloth.fuzzColorMap, 0);
  const auto shown = pixel(both, cloth.fuzzColorMap);
  // 55 of 255 is 0.216, as pictures have it 0.498.
  EXPECT_NEAR(shown[0], 100, 1);
  EXPECT_NEAR(shown[1], 50, 1);
  EXPECT_NEAR(shown[2], 25, 1);
  ASSERT_GE(cloth.fuzzRoughnessMap, 0);
  EXPECT_EQ(pixel(both, cloth.fuzzRoughnessMap).at(3), 55);

  const auto colored = of(kOpenPbr, "        float inputs:fuzz_weight = 0.5\n" +
                                        from("color3f", "fuzz_color", "Color"));
  EXPECT_FLOAT_EQ(colored.materials[0].fuzzWeight, 0.5f);
  ASSERT_GE(colored.materials[0].fuzzColorMap, 0);
  EXPECT_EQ(colored.textures[colored.materials[0].fuzzColorMap].key,
            "color.png");

  const auto gltf =
      of("ND_gltf_pbr_surfaceshader", from("color3f", "sheen_color", "Color"));
  EXPECT_FLOAT_EQ(gltf.materials[0].fuzzWeight, 1.0f);
  EXPECT_GE(gltf.materials[0].fuzzColorMap, 0);

  // Without any its textures are nobody's.
  const auto bare = of(kStandard, from("color3f", "sheen_color", "Color"));
  EXPECT_EQ(bare.materials[0].fuzzColorMap, -1);
  EXPECT_TRUE(bare.textures.empty());
}

// Worked out for each pixel from what a surface has for it, by the same rule as
// from numbers.
TEST(PhUsdMaterialX, StretchesHighlightsByTextures) {
  PhUsdTestFiles files;
  files.png("rough.png", {102});  // 0.4
  files.png("much.png", {191});   // 0.75
  files.png("quarter.png", {64}); // 0.25
  const std::string nodes =
      shader("Rough", "ND_image_float", file("rough.png")) +
      shader("Much", "ND_image_float", file("much.png")) +
      shader("Quarter", "ND_image_float", file("quarter.png"));
  const auto pixel = [](const Ph3dDecodeResult &result, int map, int channel) {
    return result.textures.at(map).data.data()[channel] / 255.0f;
  };
  struct Said {
    std::string id, rough, much, turn;
  };
  for (const Said &said :
       {Said{kStandard, "specular_roughness", "specular_anisotropy",
             "specular_rotation"},
        Said{"ND_gltf_pbr_surfaceshader", "roughness", "anisotropy_strength",
             "anisotropy_rotation"}}) {
    SCOPED_TRACE(said.id);
    const auto number = [](const std::string &name, float value) {
      return "        float inputs:" + name + " = " + std::to_string(value) +
             "\n";
    };
    const auto numbers =
        read(files, shader("Mtlx", said.id,
                           number(said.rough, 0.4f) + number(said.much, 0.75f)))
            .materials[0];
    EXPECT_EQ(numbers.specularRoughnessAnisotropyMap, -1);
    for (const int drawn : {1, 2, 3}) {
      SCOPED_TRACE(drawn);
      const auto result =
          read(files, shader("Mtlx", said.id,
                             (drawn & 1 ? from("float", said.rough, "Rough")
                                        : number(said.rough, 0.4f)) +
                                 (drawn & 2 ? from("float", said.much, "Much")
                                            : number(said.much, 0.75f))) +
                          nodes);
      const auto &material = result.materials[0];
      ASSERT_GE(material.metalnessRoughnessMap, 0);
      ASSERT_GE(material.specularRoughnessAnisotropyMap, 0);
      EXPECT_EQ(result.textures.size(), 2u) << "none that nothing has";
      EXPECT_NEAR(material.specularRoughness *
                      pixel(result, material.metalnessRoughnessMap, 1),
                  numbers.specularRoughness, 0.005f);
      EXPECT_NEAR(material.specularRoughnessAnisotropy *
                      pixel(result, material.specularRoughnessAnisotropyMap, 2),
                  numbers.specularRoughnessAnisotropy, 0.005f);
      EXPECT_NEAR(pixel(result, material.specularRoughnessAnisotropyMap, 0),
                  1.0f, 0.005f);
    }
    // The way alone.
    const auto turned =
        read(files, shader("Mtlx", said.id,
                           number(said.rough, 0.4f) + number(said.much, 0.75f) +
                               from("float", said.turn, "Quarter")) +
                        nodes);
    const auto &material = turned.materials[0];
    EXPECT_EQ(material.metalnessRoughnessMap, -1);
    EXPECT_FLOAT_EQ(material.specularRoughness, numbers.specularRoughness);
    ASSERT_GE(material.specularRoughnessAnisotropyMap, 0);
    const int map = material.specularRoughnessAnisotropyMap;
    // A quarter turn clockwise, or a quarter of a radian the other way.
    const bool isTurn = said.id == kStandard;
    EXPECT_NEAR(pixel(turned, map, 0),
                isTurn ? 0.5f : 0.5f + 0.5f * std::cos(0.25f), 0.01f);
    EXPECT_NEAR(pixel(turned, map, 1),
                isTurn ? 0.0f : 0.5f + 0.5f * std::sin(0.25f), 0.01f);
  }

  // OpenPBR's own is as the engine has it, and leaves the roughness alone.
  const auto open = read(
      files, shader("Mtlx", kOpenPbr,
                    from("float", "specular_roughness_anisotropy", "Much") +
                        "        float inputs:specular_roughness = 0.4\n") +
                 nodes);
  EXPECT_FLOAT_EQ(open.materials[0].specularRoughness, 0.4f);
  EXPECT_EQ(open.materials[0].metalnessRoughnessMap, -1);
  EXPECT_NEAR(pixel(open, open.materials[0].specularRoughnessAnisotropyMap, 2),
              0.75f, 0.005f);
}

// Two that lie differently have no pixel in common: each goes by the other as a
// whole, and lies as it did. Metalness stays beside the roughness.
TEST(PhUsdMaterialX, StretchesHighlightsByTexturesThatLieApart) {
  PhUsdTestFiles files;
  files.png("rough.png", {102}); // 0.4
  files.png("metal.png", {51});  // 0.2
  files.png("much.png", {191});  // 0.75
  const auto numbers = read(files, shader("Mtlx", kStandard, R"(
        float inputs:specular_roughness = 0.4
        float inputs:specular_anisotropy = 0.75
)"))
                           .materials[0];
  const auto result =
      read(files, shader("Mtlx", kStandard,
                         from("float", "specular_roughness", "Rough") +
                             from("float", "metalness", "Metal") +
                             from("float", "specular_anisotropy", "Much")) +
                      shader("Rough", "ND_image_float", file("rough.png")) +
                      shader("Metal", "ND_image_float", file("metal.png")) +
                      shader("Much", "ND_tiledimage_float",
                             file("much.png") +
                                 "        float2 inputs:uvtiling = (2, 2)\n"));
  const auto &material = result.materials[0];
  ASSERT_GE(material.metalnessRoughnessMap, 0);
  ASSERT_GE(material.specularRoughnessAnisotropyMap, 0);
  const auto pixel = [&](int map, int channel) {
    return result.textures.at(map).data.data()[channel] / 255.0f;
  };
  EXPECT_FLOAT_EQ(material.specularRoughness, 1.0f);
  EXPECT_FLOAT_EQ(material.baseMetalness, 1.0f);
  EXPECT_NEAR(pixel(material.metalnessRoughnessMap, 1),
              numbers.specularRoughness, 0.005f);
  EXPECT_NEAR(pixel(material.metalnessRoughnessMap, 2), 0.2f, 0.005f);
  EXPECT_NEAR(pixel(material.specularRoughnessAnisotropyMap, 2),
              numbers.specularRoughnessAnisotropy, 0.005f);
  PhUvPlacement second;
  second.uvSet = 1;
  EXPECT_EQ(material.mapPlacements,
            (std::vector<PhMapPlacement>{
                {PhPbrMap::SpecularRoughnessAnisotropy, second}}));
}

// The engine's own packing: roughness in green, metalness in blue, and colours
// that are encoded.
TEST(PhUsdMaterialX, TakesFilesAsTheyAreWhereItCan) {
  PhUsdTestFiles files;
  files.png("color.png", {200, 100, 50});
  files.png("orm.png", {11, 22, 33});
  files.png("normal.png", {128, 128, 255});
  const auto result = read(
      files,
      shader("Mtlx", kStandard,
             from("color3f", "base_color", "Tint") +
                 from("float", "specular_roughness", "Parts", "outg") +
                 from("float", "metalness", "Parts", "outb") +
                 from("float3", "normal", "Bump")) +
          shader("Tint", "ND_multiply_color3",
                 from("color3f", "in1", "Color") +
                     "        color3f inputs:in2 = (0.5, 1, 1)\n") +
          shader("Color", "ND_image_color3",
                 file("color.png", "srgb_texture") +
                     R"(
        string inputs:uaddressmode = "clamp"
        string inputs:vaddressmode = "mirror"
)") + shader("Parts", "ND_separate3_vector3", from("float3", "in", "Orm")) +
          shader("Orm", "ND_image_vector3", file("orm.png")) +
          shader("Bump", "ND_normalmap_float", from("float3", "in", "Normal")) +
          shader("Normal", "ND_image_vector3", file("normal.png")));
  ASSERT_EQ(result.textures.size(), 3u);
  EXPECT_EQ(result.textures[0].key, "color.png");
  EXPECT_EQ(result.textures[1].key, "orm.png");
  EXPECT_EQ(result.textures[2].key, "normal.png");
  EXPECT_EQ(result.textures[0].wrapU, PhTextureWrap::ClampToEdge);
  EXPECT_EQ(result.textures[0].wrapV, PhTextureWrap::MirroredRepeat);
  const auto &material = result.materials[0];
  EXPECT_EQ(material.baseColorMap, 0);
  EXPECT_EQ(material.metalnessRoughnessMap, 1);
  EXPECT_EQ(material.normalMap, 2);
  EXPECT_FLOAT_EQ(material.baseColor.r, 0.5f);
  EXPECT_FLOAT_EQ(material.specularRoughness, 1.0f);
  EXPECT_FLOAT_EQ(material.baseMetalness, 1.0f);
}

// What is done to a texture's numbers on the way is in the one that is made.
TEST(PhUsdMaterialX, WorksOutWhatNodesDoToATexture) {
  PhUsdTestFiles files;
  files.png("gloss.png", {51});
  files.png("color.png", {100, 150, 200});
  const auto result = read(
      files,
      shader("Mtlx", kOpenPbr,
             from("float", "specular_roughness", "Range") +
                 from("float", "base_metalness", "Mix") +
                 from("color3f", "base_color", "Swapped")) +
          // 1 - 0.2 = 0.8, of 0.5 to 1: 0.9.
          shader("Range", "ND_remap_float", from("float", "in", "Invert") + R"(
        float inputs:outlow = 0.5
        float inputs:outhigh = 1
)") + shader("Invert", "ND_invert_float", from("float", "in", "Gloss")) +
          shader("Gloss", "ND_image_float", file("gloss.png")) +
          // A fifth of the way from 1 to 0.
          shader("Mix", "ND_mix_float",
                 "        float inputs:bg = 1\n        float inputs:fg = 0\n" +
                     from("float", "mix", "Gloss")) +
          shader("Swapped", "ND_combine3_color3",
                 from("float", "in1", "Parts", "outb") +
                     from("float", "in2", "Parts", "outg") +
                     "        float inputs:in3 = 1\n") +
          shader("Parts", "ND_separate3_color3",
                 from("color3f", "in", "Color")) +
          shader("Color", "ND_image_color3",
                 file("color.png", "srgb_texture")));
  const auto &material = result.materials[0];
  ASSERT_GE(material.metalnessRoughnessMap, 0);
  const auto &packed = result.textures[material.metalnessRoughnessMap];
  EXPECT_NEAR(packed.data.data()[1], 230, 1);
  EXPECT_NEAR(packed.data.data()[2], 204, 1);
  ASSERT_GE(material.baseColorMap, 0);
  const uint8_t *color = result.textures[material.baseColorMap].data.data();
  EXPECT_NEAR(color[0], 200, 1);
  EXPECT_NEAR(color[1], 150, 1);
  EXPECT_EQ(color[2], 255);
}

TEST(PhUsdMaterialX, FlattensNormalsAsFarAsItIsTold) {
  PhUsdTestFiles files;
  files.png("normal.png", {255, 0, 255});
  const auto result = read(
      files, shader("Mtlx", kOpenPbr, from("float3", "geometry_normal", "N")) +
                 shader("N", "ND_normalmap_float",
                        from("float3", "in", "Image") +
                            "        float inputs:scale = 0.5\n") +
                 shader("Image", "ND_image_vector3", file("normal.png")));
  ASSERT_GE(result.materials[0].normalMap, 0);
  const uint8_t *normal =
      result.textures[result.materials[0].normalMap].data.data();
  EXPECT_NEAR(normal[0], 191, 1);
  EXPECT_NEAR(normal[1], 64, 1);
  EXPECT_NEAR(normal[2], 255, 1);
}

TEST(PhUsdMaterialX, ReadsTheTexturesOfEverySurfacesCoat) {
  PhUsdTestFiles files;
  files.png("coat.png", {100, 22, 33});
  files.png("scratches.png", {128, 128, 255});
  files.png("bumps.png", {120, 130, 255});
  struct Names {
    const char *id, *weight, *roughness, *coatNormal, *normal;
  };
  const std::string nodes =
      shader("Half", "ND_multiply_float",
             from("float", "in1", "Parts", "outr") +
                 "        float inputs:in2 = 0.5\n") +
      shader("Parts", "ND_separate3_vector3", from("float3", "in", "Coat")) +
      shader("Coat", "ND_image_vector3", file("coat.png")) +
      shader("Scratched", "ND_normalmap_float",
             from("float3", "in", "Scratches")) +
      shader("Scratches", "ND_image_vector3", file("scratches.png")) +
      shader("Bumped", "ND_normalmap_float", from("float3", "in", "Bumps")) +
      shader("Bumps", "ND_image_vector3", file("bumps.png"));
  for (const Names &names :
       {Names{kOpenPbr.c_str(), "coat_weight", "coat_roughness",
              "geometry_coat_normal", "geometry_normal"},
        Names{kStandard.c_str(), "coat", "coat_roughness", "coat_normal",
              "normal"},
        Names{"ND_gltf_pbr_surfaceshader", "clearcoat", "clearcoat_roughness",
              "clearcoat_normal", "normal"},
        Names{"ND_UsdPreviewSurface_surfaceshader", "clearcoat",
              "clearcoatRoughness", nullptr, "normal"}}) {
    SCOPED_TRACE(names.id);
    const std::string inputs =
        from("float", names.weight, "Half") +
        from("float", names.roughness, "Parts", "outg") +
        from("float3", names.normal, "Bumped") +
        (names.coatNormal ? from("float3", names.coatNormal, "Scratched") : "");
    const auto result = read(files, shader("Mtlx", names.id, inputs) + nodes);
    const auto &material = result.materials[0];
    const auto keyOf = [&](int map) {
      return map < 0 ? std::string() : result.textures.at(map).key;
    };
    EXPECT_FLOAT_EQ(material.coatWeight, 1.0f);
    EXPECT_FLOAT_EQ(material.coatRoughness, 1.0f);
    ASSERT_EQ(keyOf(material.coatWeightMap), "Paint.coatWeight");
    EXPECT_EQ(result.textures[material.coatWeightMap].data.data()[0], 50);
    EXPECT_EQ(keyOf(material.coatRoughnessMap), "coat.png");
    EXPECT_EQ(keyOf(material.normalMap), "bumps.png");
    EXPECT_EQ(keyOf(material.coatNormalMap),
              names.coatNormal ? "scratches.png" : "bumps.png")
        << "one that has none of its own goes by what is below it";
  }
}

// As MaterialX's place2d and tiledimage do it: about a pivot, and a scale that
// makes the picture larger.
TEST(PhUsdMaterialX, LaysTexturesOutAsItsNodesSay) {
  PhUsdTestFiles files;
  files.png("a.png", {1, 2, 3});
  const auto corner = [&](const std::string &image, const std::string &inputs,
                          const std::string &others = {}) {
    const auto result =
        read(files,
             shader("Mtlx", kOpenPbr, from("color3f", "base_color", "Image")) +
                 shader("Image", image, file("a.png") + inputs) + others);
    // Of the vertex at (1, 0, 0); the engine counts V from the top.
    for (const auto &vertex : result.primitives.at(0).mesh.vertices)
      if (vertex.position.x() == 1.0f && vertex.position.y() == 0.0f)
        return PhVector2f(vertex.texCoord.x(), 1.0f - vertex.texCoord.y());
    return PhVector2f(-1.0f, -1.0f);
  };
  // (1, 0) times (2, 4), less (0.5, 0.25).
  const PhVector2f tiled = corner("ND_tiledimage_color3", R"(
        float2 inputs:uvtiling = (2, 4)
        float2 inputs:uvoffset = (0.5, 0.25)
)");
  EXPECT_NEAR(tiled.x(), 1.5f, 1e-5f);
  EXPECT_NEAR(tiled.y(), -0.25f, 1e-5f);

  const PhVector2f placed =
      corner("ND_image_color3", from("float2", "texcoord", "Place"),
             shader("Place", "ND_place2d_vector2",
                    R"(
        float2 inputs:pivot = (0.5, 0.5)
        float2 inputs:scale = (2, 1)
        float inputs:rotate = 90
        float2 inputs:offset = (0.1, 0)
)" + from("float2", "texcoord", "Set")) +
                 shader("Set", "ND_geompropvalue_vector2",
                        "        string inputs:geomprop = \"st\"\n"));
  // (0.5, -0.5) halved along U is (0.25, -0.5); turned (u, v) -> (v, -u) it is
  // (-0.5, -0.25); less the offset and back from the pivot.
  EXPECT_NEAR(placed.x(), -0.1f, 1e-5f);
  EXPECT_NEAR(placed.y(), 0.25f, 1e-5f);

  const PhVector2f second = corner(
      "ND_image_color3", from("float2", "texcoord", "Uv"),
      shader("Uv", "ND_texcoord_vector2", "        int inputs:index = 1\n"));
  EXPECT_NEAR(second.x(), 6.0f, 1e-5f);
  EXPECT_NEAR(second.y(), 5.0f, 1e-5f);
}

// A network that is not read whole gives way to the UsdPreviewSurface beside
// it; without one it is made of what is.
TEST(PhUsdMaterialX, GivesWayWhereItIsNotRead) {
  PhUsdTestFiles files;
  const std::string preview = R"(
    token outputs:surface.connect = </Paint/Preview.outputs:surface>
    def Shader "Preview"
    {
        uniform token info:id = "UsdPreviewSurface"
        color3f inputs:diffuseColor = (0.1, 0.2, 0.3)
        token outputs:surface
    }
)";
  const std::string whole = shader("Mtlx", kOpenPbr, R"(
        color3f inputs:base_color = (0.5, 0.5, 0.5)
)");
  EXPECT_FLOAT_EQ(read(files, whole, preview).materials[0].baseColor.r, 0.5f);

  const std::string part =
      shader("Mtlx", kOpenPbr,
             from("color3f", "base_color", "Noise") +
                 "        float inputs:specular_roughness = 0.9\n") +
      shader("Noise", "ND_fractal3d_color3", "");
  EXPECT_FLOAT_EQ(read(files, part, preview).materials[0].baseColor.r, 0.1f);
  const auto alone = read(files, part).materials[0];
  EXPECT_FLOAT_EQ(alone.baseColor.r, 0.8f);
  EXPECT_FLOAT_EQ(alone.specularRoughness, 0.9f);
}

// Values and inputs handed through a node graph, as every exporter writes them.
TEST(PhUsdMaterialX, LooksThroughNodeGraphs) {
  PhUsdTestFiles files;
  files.png("color.png", {200, 100, 50});
  const auto result = read(files, R"(
    asset inputs:picture = @color.png@ (colorSpace = "srgb_texture")
    def NodeGraph "Graph"
    {
        asset inputs:file.connect = </Paint.inputs:picture>
        color3f outputs:color.connect = </Paint/Graph/Image.outputs:out>
        def Shader "Image"
        {
            uniform token info:id = "ND_image_color3"
            asset inputs:file.connect = </Paint/Graph.inputs:file>
            color3f outputs:out
        }
    }
)" + shader("Mtlx", kStandard,
            "        color3f inputs:base_color.connect = "
            "</Paint/Graph.outputs:color>\n"));
  ASSERT_EQ(result.textures.size(), 1u);
  EXPECT_EQ(result.materials[0].baseColorMap, 0);
  EXPECT_FLOAT_EQ(result.materials[0].baseColor.r, 1.0f);
}
