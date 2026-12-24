#include <resource/graph/PhGlslShaderResource.hpp>
#include <serialization/PhArchive.hpp>
#include "PhGlslShader.hpp"
#include "PhGlslWriter.hpp"
#include "PhShaderCross.hpp"
#include "PhShaderGraphTesting.hpp"

#include <string>
#include <vector>

#include <gtest/gtest.h>

// Shaders in ISF and of Shadertoy: what is read of them, and that they compile.
// What they draw is in PhantomLayerShaderTest.
namespace {

using Of = PhGlslShader::Image::Of;

PhGlslShader read(const std::string &text, const std::string &vertex = {}) {
  PhGlslShader shader = PhGlslShader::read(text, vertex);
  EXPECT_EQ(shader.error, "");
  return shader;
}

std::string errorOf(const std::string &text) {
  return PhGlslShader::read(text, {}).error;
}

// What is wrong with it once it is compiled; empty when nothing is.
std::string problems(const std::string &text, const std::string &vertex = {}) {
  static const PhShaderCross compiler(bundle());
  const TempProject project;
  return ::text(compiled(
      compiler, PhArchive::object({{"text", text}, {"vertex", vertex}}),
      PhGlslShaderResource::kFamily, project.path));
}

constexpr const char *kIsf = R"(/*{
  "INPUTS": [
    {"NAME": "inputImage", "TYPE": "image"},
    {"NAME": "amount", "TYPE": "float", "LABEL": "How much",
     "DEFAULT": 0.25, "MIN": -1, "MAX": 2},
    {"NAME": "on", "TYPE": "bool", "DEFAULT": true},
    {"NAME": "mode", "TYPE": "long", "VALUES": [3, 5],
     "LABELS": ["Soft", "Hard"], "DEFAULT": 5},
    {"NAME": "tint", "TYPE": "color", "DEFAULT": [1, 0.5, 0, 1]},
    {"NAME": "center", "TYPE": "point2D", "DEFAULT": [0.5, 0.25]}
  ],
  "PASSES": [
    {"TARGET": "small", "WIDTH": "$WIDTH/4", "HEIGHT": "$HEIGHT", "FLOAT": true},
    {"TARGET": "trail", "PERSISTENT": true},
    {}
  ]
}*/
void main() {
  if (PASSINDEX == 0)
    gl_FragColor = IMG_THIS_PIXEL(inputImage) * amount;
  else if (PASSINDEX == 1)
    gl_FragColor = max(IMG_NORM_PIXEL(small, isf_FragNormCoord),
                       IMG_THIS_PIXEL(trail) * 0.9);
  else
    gl_FragColor = on && mode == 5 ? IMG_PIXEL(trail, gl_FragCoord.xy) * tint
                                   : vec4(center, TIME, 1.0);
}
)";

} // namespace

TEST(PhGlslShader, AnIsfShaderSaysWhatItIsGiven) {
  const PhGlslShader shader = read(kIsf);
  ASSERT_EQ(shader.textures.size(), 1u);
  EXPECT_EQ(shader.textures[0].name, "inputImage");
  ASSERT_EQ(shader.values.size(), 5u);
  const auto &amount = shader.values[0].parameter;
  EXPECT_EQ(amount.name, "amount");
  EXPECT_EQ(amount.type, "float");
  EXPECT_EQ(amount.description, "How much");
  EXPECT_FLOAT_EQ(amount.value[0], 0.25f);
  EXPECT_FLOAT_EQ(amount.min, -1.0f);
  EXPECT_FLOAT_EQ(amount.max, 2.0f);
  EXPECT_EQ(shader.values[1].parameter.type, "bool");
  EXPECT_FLOAT_EQ(shader.values[1].parameter.value[0], 1.0f);
  const auto &mode = shader.values[2].parameter;
  EXPECT_EQ(mode.type, "float");
  EXPECT_FLOAT_EQ(mode.value[0], 5.0f);
  ASSERT_EQ(mode.choices.size(), 2u);
  EXPECT_EQ(mode.choices[1].name, "Hard");
  EXPECT_FLOAT_EQ(mode.choices[1].value, 5.0f);
  EXPECT_EQ(shader.values[3].parameter.type, "color");
  EXPECT_FLOAT_EQ(shader.values[3].parameter.value[1], 0.5f);
  EXPECT_EQ(shader.values[4].parameter.type, "float2");
  EXPECT_FLOAT_EQ(shader.values[4].parameter.value[1], 0.25f);
  EXPECT_TRUE(shader.usesTime);
  EXPECT_TRUE(shader.readsPicture());
}

TEST(PhGlslShader, AnIsfTargetIsWhatWasLastDrawnIntoIt) {
  const PhGlslShader shader = read(kIsf);
  ASSERT_EQ(shader.passes.size(), 3u);
  EXPECT_EQ(shader.passes[0].width, "WIDTH/4");
  EXPECT_EQ(shader.passes[0].height, "") << "the layer's own";
  EXPECT_TRUE(shader.passes[0].data);
  EXPECT_FALSE(shader.passes[0].kept);
  EXPECT_TRUE(shader.passes[1].kept);
  const auto of = [&](size_t pass, const std::string &name) {
    for (const auto &image : shader.passes[pass].images)
      if (image.name == name)
        return image;
    ADD_FAILURE() << name;
    return PhGlslShader::Image();
  };
  // Not there yet, and it does not stay.
  EXPECT_EQ(of(0, "small").of, Of::Nothing);
  EXPECT_EQ(of(1, "small").of, Of::Pass);
  EXPECT_EQ(of(1, "trail").of, Of::Previous);
  EXPECT_EQ(of(2, "trail").of, Of::Pass);
  EXPECT_EQ(of(2, "trail").index, 1u);
}

TEST(PhGlslShader, TheProgramReadsThePictureFirst) {
  const auto source = phGlslSource(kIsf, {});
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  const auto &program = source.program;
  EXPECT_TRUE(program.usesPicture);
  EXPECT_TRUE(program.tellsFrame);
  // The layer's picture, then the shader's three.
  ASSERT_EQ(program.passes.size(), 4u);
  ASSERT_EQ(source.passes.size(), 4u);
  EXPECT_TRUE(program.passes[0].reads.picture);
  EXPECT_FALSE(phIsGlsl(source.passes[0].code));
  EXPECT_TRUE(phIsGlsl(source.passes[1].code));
  EXPECT_EQ(program.passes[2].reads.previous, std::vector<size_t>{2});
  EXPECT_EQ(program.reads.passes, std::vector<size_t>{3});
  EXPECT_FALSE(phIsGlsl(source.code));
}

TEST(PhGlslShader, ShadertoysTabsReadEachOther) {
  const PhGlslShader shader = read(R"(#tab Common
float halved(float x) { return x * 0.5; }
#tab Buffer A
#iChannel0 "self"
#iChannel1 "Buffer B"
void mainImage(out vec4 c, in vec2 p) {
  c = texelFetch(iChannel0, ivec2(p), 0) + texelFetch(iChannel1, ivec2(p), 0);
}
#tab Buffer B
#iChannel0 "Buffer A"
#iChannel0::Filter "Mipmap"
void mainImage(out vec4 c, in vec2 p) { c = texture(iChannel0, p); }
#tab Image
#iChannel0 "Buffer B"
void mainImage(out vec4 c, in vec2 p) {
  c = texture(iChannel0, p) + texture(iChannel2, p);
}
)");
  ASSERT_EQ(shader.passes.size(), 3u);
  const auto &a = shader.passes[0], &b = shader.passes[1];
  EXPECT_EQ(a.name, "Buffer A");
  ASSERT_EQ(a.images.size(), 2u);
  EXPECT_EQ(a.images[0].of, Of::Previous);
  EXPECT_EQ(a.images[1].of, Of::Previous) << "drawn after it";
  EXPECT_EQ(b.images[0].of, Of::Pass) << "drawn before it";
  EXPECT_TRUE(a.kept && b.kept && a.data && a.mipmaps);
  EXPECT_FALSE(b.mipmaps);
  ASSERT_EQ(shader.textures.size(), 1u);
  EXPECT_EQ(shader.textures[0].name, "iChannel2");
  EXPECT_FALSE(shader.readsPicture());
  EXPECT_TRUE(shader.usesTime) << "it goes on from the frame before";
}

TEST(PhGlslShader, ShadertoysExportIsRead) {
  const std::string file = R"({"Shader": {"info": {"id": "x"}, "renderpass": [
    {"type": "image", "name": "Image", "outputs": [{"id": 37}],
     "code": "void mainImage(out vec4 c, in vec2 p) { c = texture(iChannel0, p) + texture(iChannel1, p) + texture(iChannel2, vec3(p, 1)) + texture(iChannel3, p) + own(); }",
     "inputs": [
       {"id": 257, "ctype": "buffer", "channel": 0, "sampler": {}},
       {"id": 9, "ctype": "texture", "src": "/media/a/noise.png", "channel": 1,
        "sampler": {"filter": "mipmap", "wrap": "repeat", "vflip": "false"}},
       {"id": 5, "ctype": "cubemap", "src": "/media/a/sky.jpg", "channel": 2},
       {"id": 4, "ctype": "keyboard", "channel": 3}]},
    {"type": "buffer", "name": "Buf A", "outputs": [{"id": 257}],
     "code": "void mainImage(out vec4 c, in vec2 p) { c = texture(iChannel3, p); }",
     "inputs": [{"id": 9, "ctype": "texture", "src": "/media/a/noise.png",
                 "channel": 3}]},
    {"type": "common", "name": "Common", "code": "vec4 own() { return vec4(iTime); }"},
    {"type": "sound", "name": "Sound", "code": "vec2 mainSound(float t) { return vec2(0); }"}
  ]}})";
  const PhGlslShader shader = read(file);
  ASSERT_EQ(shader.passes.size(), 2u);
  // The noise is one picture, though two tabs have it.
  ASSERT_EQ(shader.textures.size(), 2u);
  EXPECT_NE(shader.textures[0].description.find("noise.png"),
            std::string::npos);
  const auto &images = shader.passes[1].images;
  ASSERT_EQ(images.size(), 4u);
  EXPECT_EQ(images[0].of, Of::Pass);
  EXPECT_FALSE(images[1].upward);
  EXPECT_EQ(images[1].index, shader.passes[0].images[0].index);
  EXPECT_EQ(images[3].of, Of::Nothing);
  EXPECT_EQ(problems(file), "");
}

TEST(PhGlslShader, AUniformOfItsOwnIsAValue) {
  const PhGlslShader shader = read(R"(
uniform float speed = -2.5;
uniform vec3 tint = vec3(0.5);
uniform vec3 iResolution;
void mainImage(out vec4 c, in vec2 p) { c = vec4(tint * speed + iMouse.x, 1); }
)");
  ASSERT_EQ(shader.values.size(), 3u);
  EXPECT_EQ(shader.values[0].parameter.name, "speed");
  EXPECT_FLOAT_EQ(shader.values[0].parameter.value[0], -2.5f);
  EXPECT_EQ(shader.values[1].parameter.type, "float3");
  EXPECT_FLOAT_EQ(shader.values[1].parameter.value[2], 0.5f);
  EXPECT_EQ(shader.values[2].parameter.name, "iMouse");
  EXPECT_FALSE(shader.usesTime);
}

TEST(PhGlslShader, SaysWhyThereIsNone) {
  EXPECT_NE(errorOf("void main() {}").find("Neither"), std::string::npos);
  EXPECT_NE(errorOf("/*{\"INPUTS\": [}*/ void main() {}").find("JSON"),
            std::string::npos);
  EXPECT_NE(errorOf("{\"a\": 1}").find("Shadertoy"), std::string::npos);
  EXPECT_NE(errorOf("#tab Image\n#iChannel0 \"Buffer C\"\n"
                    "void mainImage(out vec4 c, in vec2 p) "
                    "{ c = texture(iChannel0, p); }")
                .find("Buffer C"),
            std::string::npos);
  EXPECT_NE(errorOf("#tab Buffer A\nvoid mainImage(out vec4 c, in vec2 p) {}")
                .find("Image"),
            std::string::npos);
  EXPECT_NE(errorOf("/*{\"INPUTS\": [{\"NAME\": \"a\", \"TYPE\": \"cube\"}]}*/"
                    "void main() {}")
                .find("cube"),
            std::string::npos);
}

TEST(PhGlslShader, CompilesWhatOlderGlslAllows) {
  EXPECT_EQ(problems(kIsf), "");
  // What is a word of the language now, a built-in function replaced, one that
  // gives nothing back at times, and the precision only of some.
  EXPECT_EQ(problems(R"(
#ifdef GL_ES
precision mediump float;
#endif
#define R iResolution
#define T(p) texture(iChannel0, (p) / R.xy, -1.0)
struct Hit { float sample; vec3 buffer; };
const int steps[3] = int[3](1, 2, 3);
float round(highp float x) { return floor(x + 0.5); }
float distance(vec2 a, vec2 b) { return length(a - b) * 2.0; }
float open(float x) { if (x > 0.5) return x; }
vec4 tap(sampler2D from, vec2 p) { return textureLod(from, p, 0.0); }
mat2 turn(float a) { return mat2(cos(a), -sin(a), sin(a), cos(a)); }
uint hash(uint x) { x ^= x >> 16u; return x * 0x7feb352du; }
void mainImage(out vec4 c, in vec2 p) {
  Hit hit = Hit(round(p.x), vec3(distance(p, R.xy)));
  p *= turn(iTime);
  c = T(p) + tap(iChannel1, p) + vec4(hit.buffer, open(hit.sample));
  c.x += dFdy(p.y) + float(hash(uint(iFrame)) & 7u) + float(steps[iFrame % 3]);
  c += vec4(textureSize(iChannel0, 0), iChannelResolution[1].xy) + iDate;
}
)"),
            "");
}

TEST(PhGlslShader, AVertexShaderHandsItsPlacesOn) {
  const std::string vertex = R"(
#if __VERSION__ <= 120
varying vec2 left_coord;
#else
out vec2 left_coord;
#endif
float twice(float x) { return x * 2.0; }
void main() {
  isf_vertShaderInit();
  left_coord = isf_FragNormCoord - vec2(twice(1.0) / RENDERSIZE.x, 0.0);
}
)";
  const std::string code =
      R"(/*{"INPUTS": [{"NAME": "inputImage", "TYPE": "image"}]}*/
#if __VERSION__ <= 120
varying vec2 left_coord;
#else
in vec2 left_coord;
#endif
float twice(float x) { return x + x; }
void main() {
  gl_FragColor = twice(0.5) * IMG_NORM_PIXEL(inputImage, left_coord);
}
)";
  EXPECT_EQ(problems(code, vertex), "");
  EXPECT_NE(problems(code), "") << "it needs the other file";
}

TEST(PhGlslShader, NamesTheLineThatDoesNotCompile) {
  EXPECT_NE(problems("void mainImage(out vec4 c, in vec2 p) {\n"
                     "  c = vec4(1.0);\n  c += nothing;\n}\n")
                .find("Line 3: 'nothing'"),
            std::string::npos);
  const std::string tabs = problems("#tab Buffer A\n"
                                    "void mainImage(out vec4 c, in vec2 p) {\n"
                                    "  c = vec4(nothing);\n}\n#tab Image\n"
                                    "#iChannel0 \"Buffer A\"\n"
                                    "void mainImage(out vec4 c, in vec2 p) "
                                    "{ c = texture(iChannel0, p); }\n");
  EXPECT_NE(tabs.find("Buffer A, Line 3: 'nothing'"), std::string::npos)
      << tabs;
}

TEST(PhGlslShader, ANewOneCompiles) {
  EXPECT_EQ(problems(PhGlslShaderResource::newFile("")), "");
}
