#include "PhGlslWriter.hpp"

#include "PhGlslShader.hpp"

#include <algorithm>
#include <format>
#include <functional>
#include <utility>

namespace {

using Program = PhShaderGraphProgram;
using Image = PhGlslShader::Image;
using Pass = PhGlslShader::Pass;

constexpr std::string_view kVersion = "#version 450\n";

// What a layer's shader that reads one picture is, but for its main().
std::string layerStart(const char *picture, bool isPass) {
  return std::format("// Written by the Shader Graph plugin.\n{0}"
                     "cbuffer MaterialBlock : register(b0, space3)\n{{\n"
                     "    float4 phLayer;\n    float4 phTint;\n"
                     "    float4 phSource;\n    int4 phTextures;\n}};\n"
                     "Texture2D {1} : register(t0, space2);\n"
                     "SamplerState {1}Sampler : register(s0, space2);\n"
                     "#include \"shader_graph_layer.hlsli\"\n"
                     "float4 main(PhGraphInput input) : SV_Target\n{{\n"
                     "    PhGraphPoint at = phGraphPoint(input);\n",
                     isPass ? "#define PH_GRAPH_PASS 1\n" : "", picture);
}

// The layer's own picture, for the shader to read as it was made.
std::string pictureCode() {
  return layerStart("phPicture", true) +
         "    return phGraphStore(phGraphPicture(phPicture.Sample("
         "phPictureSampler, phGraphPictureUv(phPicture, at.uv))));\n}\n";
}

// What the last pass came to, on the layer.
std::string shownCode(bool asItIs) {
  return layerStart("phPass0", false) +
         std::format("    float4 drawn = phPass0.Sample(phPass0Sampler, "
                     "at.uv);\n{}    return phGraphLayer(drawn.rgb, "
                     "drawn.a);\n}}\n",
                     asItIs ? "" : "    drawn = phGraphTake(drawn);\n");
}

// One of the pictures a pass reads, and what it is bound as.
struct Bound {
  const Image *image = nullptr;
  int slot = -1; // of its sampler; none: there is nothing there
  // Of a texture, its bit in phTextures, and the sampler of the layer's
  // picture for when it is not given.
  int bit = -1;
  int instead = -1;
  bool mipmaps = false;

  bool isPass() const { return slot >= 0 && bit < 0; }
};

// How a picture is read: what its sampler is asked with, given where.
enum class Read { Plain, Lod, Grad };

// Written in a function with uv, and by the kind of read bias, lod, or dx and
// dy.
std::string readOf(const Bound &bound, Read read) {
  const Image &image = *bound.image;
  std::string code;
  const std::string sampler = std::format("phSampler{}", bound.slot);
  if (image.upward)
    code += "uv.y = 1.0 - uv.y;";
  if (!bound.isPass()) {
    // Its own sampler has how it repeats, and how smooth it is.
    const std::string given =
        read == Read::Plain ? std::format("texture({}, uv, bias)", sampler)
        : read == Read::Lod
            ? std::format("textureLod({}, uv, lod)", sampler)
            : std::format("textureGrad({}, uv, dx, dy)", sampler);
    return code + std::format(" return phGiven({0}) ? phColor({1}, {0}) : {2};",
                              bound.bit, given,
                              bound.instead < 0
                                  ? std::string("vec4(0.0)")
                                  : std::format("phStraight(textureLod("
                                                "phSampler{}, uv, 0.0))",
                                                bound.instead));
  }
  // The slope of what does not jump at the picture's edge.
  const bool levels = bound.mipmaps && !image.nearest;
  if (levels && read == Read::Plain)
    code += " vec2 dx = dFdx(uv) * exp2(bias), dy = dFdy(uv) * exp2(bias);";
  if (image.repeats)
    code += " uv = fract(uv);";
  if (image.nearest)
    code += std::format(" vec2 size = vec2(textureSize({}, 0));"
                        " uv = (floor(uv * size) + 0.5) / size;",
                        sampler);
  if (!levels)
    return code + std::format(" return textureLod({}, uv, 0.0);", sampler);
  return code +
         (read == Read::Lod
              ? std::format(" return textureLod({}, uv, lod);", sampler)
              : std::format(" return textureGrad({}, uv, dx, dy);", sampler));
}

class PassWriter {
public:
  PassWriter(const PhGlslShader &shader, size_t index, size_t values)
      : _shader(shader), _pass(shader.passes[index]), _index(index),
        _values(values), _before(shader.readsPicture() ? 1 : 0) {
    bind();
  }

  PhShaderGraphReads reads;

  std::string write() const {
    const bool isf = _shader.kind == PhGlslShader::Kind::Isf;
    std::string code(kVersion);
    // The lines of what is wrong are those of the shader as it was written.
    code += "#extension GL_GOOGLE_cpp_style_line_directive : enable\n"
            "layout(location = 0) in vec2 phUv;\n"
            "layout(location = 0) out vec4 phOut;\n"
            "layout(std140, set = 3, binding = 0) uniform MaterialBlock\n{\n"
            "    vec4 phLayer;\n    vec4 phTint;\n    vec4 phSource;\n"
            "    ivec4 phTextures;\n";
    if (_values > 0)
      code += std::format("    vec4 phValues[{}];\n", _values);
    code += "    vec4 phFrame;\n    vec4 phDate;\n};\n";
    for (size_t slot = 0; slot < reads.count(); ++slot)
      code += std::format("layout(set = 2, binding = {0}) uniform sampler2D "
                          "phSampler{0};\n",
                          slot);
    code += pictures();
    code += "vec4 phFragCoord = vec4(floor(phUv.x * phFrame.x) + 0.5, "
            "phFrame.y - floor(phUv.y * phFrame.y) - 0.5, 0.0, 1.0);\n"
            "#define phDfdy(x) (-dFdy(x))\n";
    for (size_t i = 0; i < _shader.values.size(); ++i)
      code += valueCode(_shader.values[i], i);
    for (size_t i = 0; i < _bound.size(); ++i)
      code += std::format("const int {} = {};\n", _bound[i].image->name, i);
    code += isf ? isfNames() : shadertoyNames();

    const auto place = [&](const std::string &part) {
      return std::format("#line 1 \"glsl:{}\"\n", part);
    };
    if (!_shader.common.empty())
      code += place("Common") + _shader.common;
    if (!_shader.vertex.empty())
      code += place("vs") + _shader.vertex;
    code += place(_pass.name) + _pass.code;
    code += place("") + mainCode();
    return code;
  }

private:
  void bind() {
    const auto place = [](std::vector<size_t> &list, size_t index) {
      const auto found = std::ranges::find(list, index);
      const size_t at = static_cast<size_t>(found - list.begin());
      if (found == list.end())
        list.push_back(index);
      return static_cast<int>(at);
    };
    // Their places among those of their kind; then, all known, among all.
    for (const Image &image : _pass.images) {
      Bound bound{.image = &image};
      switch (image.of) {
      case Image::Of::Nothing:
        break;
      case Image::Of::Texture:
        bound.slot = bound.bit = place(reads.textures, image.index);
        if (image.orPicture)
          bound.instead = place(reads.passes, 0);
        break;
      case Image::Of::Pass:
        bound.slot = place(reads.passes, image.index + _before);
        bound.mipmaps = _shader.passes[image.index].mipmaps;
        break;
      case Image::Of::Previous:
        bound.slot = place(reads.previous, image.index + _before);
        bound.mipmaps = _shader.passes[image.index].mipmaps;
        break;
      }
      _bound.push_back(bound);
    }
    const int textures = static_cast<int>(reads.textures.size());
    const int passes = static_cast<int>(reads.passes.size());
    for (Bound &bound : _bound) {
      if (bound.instead >= 0)
        bound.instead += textures;
      if (bound.image->of == Image::Of::Pass)
        bound.slot += textures;
      else if (bound.image->of == Image::Of::Previous)
        bound.slot += textures + passes;
    }
  }

  // A case for each picture. In GLSL for Vulkan a sampler cannot be handed
  // about as these shaders do, so a picture is its number.
  std::string
  choice(const std::string &head, const std::string &otherwise,
         const std::function<std::string(const Bound &)> &each) const {
    std::string code = head + "\n{\n    switch (image) {\n";
    for (size_t i = 0; i < _bound.size(); ++i)
      if (_bound[i].slot >= 0)
        code += std::format("    case {}: {{ {} }}\n", i, each(_bound[i]));
    return code + "    default: break;\n    }\n    return " + otherwise +
           ";\n}\n";
  }

  std::string pictures() const {
    std::string code =
        "bool phGiven(int bit) { return ((phTextures.x >> bit) & 1) != 0; }\n"
        "vec4 phStraight(vec4 texel)\n{\n"
        "    return texel.a > 0.0 ? vec4(texel.rgb / texel.a, texel.a) : "
        "vec4(0.0);\n}\n"
        "vec4 phColor(vec4 texel, int bit)\n{\n"
        "    if (((phTextures.z >> bit) & 1) != 0 && texel.a > 0.0)\n"
        "        texel.rgb /= clamp(texel.a, 0.0, 1.0);\n"
        "    if (((phTextures.y >> bit) & 1) != 0)\n"
        "        texel.rgb = pow(max(texel.rgb, 0.0), vec3(1.0 / 2.2));\n"
        "    return texel;\n}\n";
    const auto read = [](Read how) {
      return [how](const Bound &bound) { return readOf(bound, how); };
    };
    code += choice("vec4 phTexture(int image, vec2 uv, float bias)",
                   "vec4(0.0)", read(Read::Plain));
    code += choice("vec4 phTextureLod(int image, vec2 uv, float lod)",
                   "vec4(0.0)", read(Read::Lod));
    code += choice("vec4 phTextureGrad(int image, vec2 uv, vec2 dx, vec2 dy)",
                   "vec4(0.0)", read(Read::Grad));
    const auto sizeOf = [](const Bound &bound) {
      const std::string size =
          std::format("textureSize(phSampler{}, {})", bound.slot,
                      bound.isPass() && !bound.mipmaps ? "0" : "lod");
      return bound.instead < 0 ? std::format("return {};", size)
                               : std::format("return phGiven({}) ? {} : "
                                             "textureSize(phSampler{}, 0);",
                                             bound.bit, size, bound.instead);
    };
    code +=
        choice("ivec2 phTextureSize(int image, int lod)", "ivec2(1)", sizeOf);
    code += choice(
        "vec4 phTexelAt(int image, ivec2 at, int lod)", "vec4(0.0)",
        [](const Bound &bound) {
          const std::string texel =
              std::format("texelFetch(phSampler{}, at, {})", bound.slot,
                          bound.isPass() && !bound.mipmaps ? "0" : "lod");
          if (bound.isPass())
            return std::format("return {};", texel);
          return std::format("return phGiven({0}) ? phColor({1}, {0}) : {2};",
                             bound.bit, texel,
                             bound.instead < 0
                                 ? std::string("vec4(0.0)")
                                 : std::format("phStraight(texelFetch("
                                               "phSampler{}, at, 0))",
                                               bound.instead));
        });
    code += choice("bool phUpward(int image)", "true", [](const Bound &bound) {
      return std::format("return {};", bound.image->upward ? "true" : "false");
    });
    // A cube map is a panorama here: all there is around, in one picture.
    code += "vec4 phTexelFetch(int image, ivec2 at, int lod)\n{\n"
            "    ivec2 size = phTextureSize(image, lod);\n"
            "    if (any(lessThan(at, ivec2(0))) || "
            "any(greaterThanEqual(at, size)))\n        return vec4(0.0);\n"
            "    if (phUpward(image))\n        at.y = size.y - 1 - at.y;\n"
            "    return phTexelAt(image, at, lod);\n}\n"
            "vec4 phTexture(int image, vec2 uv) "
            "{ return phTexture(image, uv, 0.0); }\n"
            "vec4 phTextureOffset(int image, vec2 uv, ivec2 by)\n{\n"
            "    return phTexture(image, uv + vec2(by) / "
            "vec2(phTextureSize(image, 0)), 0.0);\n}\n"
            "vec4 phTextureProj(int image, vec3 uv) "
            "{ return phTexture(image, uv.xy / uv.z, 0.0); }\n"
            "vec4 phTextureProj(int image, vec4 uv) "
            "{ return phTexture(image, uv.xy / uv.w, 0.0); }\n"
            "vec2 phAround(vec3 way)\n{\n"
            "    way = normalize(way);\n"
            "    return vec2(atan(way.x, -way.z) / 6.28318530718 + 0.5,\n"
            "                asin(clamp(way.y, -1.0, 1.0)) / 3.14159265359 + "
            "0.5);\n}\n"
            "vec4 phTextureLod(int image, vec3 way, float lod) "
            "{ return phTextureLod(image, phAround(way), lod); }\n"
            "vec4 phTexture(int image, vec3 way) "
            "{ return phTextureLod(image, phAround(way), 0.0); }\n"
            "vec4 phTexture(int image, vec3 way, float bias) "
            "{ return phTextureLod(image, phAround(way), max(bias, 0.0)); }\n";
    return code;
  }

  static std::string valueCode(const PhGlslShader::Value &value, size_t index) {
    const std::string bits = std::format("phValues[{}]", index);
    std::string given = value.type == "bool"   ? bits + ".x != 0.0"
                        : value.type == "int"  ? "int(round(" + bits + ".x))"
                        : value.type == "vec2" ? bits + ".xy"
                        : value.type == "vec3" ? bits + ".xyz"
                        : value.type == "vec4" ? bits
                                               : bits + ".x";
    return std::format("{} {} = {};\n", value.type, value.name, given);
  }

  std::string isfNames() const {
    std::string code = std::format(
        "const int PASSINDEX = {};\n"
        "vec2 RENDERSIZE = phFrame.xy;\nfloat TIME = phLayer.w;\n"
        "float TIMEDELTA = phLayer.z;\nint FRAMEINDEX = int(phFrame.z);\n"
        "vec4 DATE = vec4(phDate.xyz, phFrame.w);\n"
        "vec2 isf_FragNormCoord = phFragCoord.xy / phFrame.xy;\n"
        "vec2 vv_FragNormCoord = phFragCoord.xy / phFrame.xy;\n"
        "vec4 phFragColor = vec4(0.0);\nvec4 phFragData[1];\n"
        "vec4 phPosition = vec4(0.0);\n"
        "void isf_vertShaderInit() {{}}\nvoid vv_vertShaderInit() {{}}\n"
        "vec2 IMG_SIZE(int image) {{ return vec2(phTextureSize(image, 0)); }}\n"
        "vec4 IMG_NORM_PIXEL(int image, vec2 at) "
        "{{ return phTexture(image, at, 0.0); }}\n"
        "vec4 IMG_PIXEL(int image, vec2 at) "
        "{{ return phTexture(image, at / IMG_SIZE(image), 0.0); }}\n"
        "vec4 IMG_THIS_PIXEL(int image) "
        "{{ return phTexture(image, isf_FragNormCoord, 0.0); }}\n"
        "vec4 IMG_THIS_NORM_PIXEL(int image) "
        "{{ return phTexture(image, isf_FragNormCoord, 0.0); }}\n",
        _index);
    // By its pixels, in the first version.
    code += "vec4 phTextureRect(int image, vec2 at) "
            "{ return IMG_PIXEL(image, at); }\n";
    // What the application itself told of a picture, which some go by.
    for (const Bound &bound : _bound)
      if (const std::string rect = "_" + bound.image->name + "_imgRect";
          mentions(rect))
        code += std::format("vec4 {} = vec4(0.0, 0.0, IMG_SIZE({}));\n", rect,
                            bound.image->name);
    return code;
  }

  std::string shadertoyNames() const {
    std::string sizes, times;
    for (int number = 0; number < 4; ++number) {
      const std::string name = std::format("iChannel{}", number);
      const bool there = std::ranges::any_of(_bound, [&](const Bound &bound) {
        return bound.image->name == name;
      });
      const char *comma = number > 0 ? ", " : "";
      sizes +=
          std::format("{}vec3({}, 1.0)", comma,
                      there ? std::format("vec2(phTextureSize({}, 0))", name)
                            : std::string("vec2(1.0)"));
      times += std::format("{}phLayer.w", comma);
    }
    const bool resolution = mentions("iChannelResolution");
    std::string code =
        "#define HW_PERFORMANCE 1\n"
        "vec3 iResolution = vec3(phFrame.xy, 1.0);\n"
        "float iTime = phLayer.w;\nfloat iGlobalTime = phLayer.w;\n"
        "float iTimeDelta = phLayer.z;\nint iFrame = int(phFrame.z);\n"
        "float iFrameRate = 1.0 / max(phLayer.z, 0.001);\n"
        "float iSampleRate = 44100.0;\n"
        "vec4 iDate = vec4(phDate.x, phDate.y - 1.0, phDate.z, phFrame.w);\n";
    code += std::format("float iChannelTime[4] = float[4]({});\n", times);
    if (resolution)
      code += std::format("vec3 iChannelResolution[4] = vec3[4]({});\n", sizes);
    if (_shader.mentionsMouse)
      code += "vec4 iMouse = vec4(phMouse * phFrame.xy, phMouse * "
              "phFrame.xy);\n";
    return code;
  }

  bool mentions(std::string_view name) const {
    return _pass.code.find(name) != std::string::npos ||
           _shader.vertex.find(name) != std::string::npos ||
           _shader.common.find(name) != std::string::npos;
  }

  std::string mainCode() const {
    std::string code = "void main()\n{\n";
    if (_shader.kind == PhGlslShader::Kind::Isf) {
      if (!_shader.vertex.empty())
        code += "    phVertexMain();\n";
      code +=
          std::format("    phFragData[0] = vec4(0.0);\n    phMain();\n"
                      "    vec4 drawn = {};\n",
                      mentions("phFragData") ? "phFragData[0]" : "phFragColor");
    } else {
      code += "    vec4 drawn = vec4(0.0, 0.0, 0.0, 1.0);\n"
              "    mainImage(drawn, phFragCoord.xy);\n";
    }
    // A number that is none would stay, and spread (phGraphKeep).
    code += "    uvec4 bits = floatBitsToUint(drawn) & 0x7fffffffu;\n"
            "    drawn = mix(drawn, vec4(0.0), "
            "greaterThan(bits, uvec4(0x7f800000u)));\n";
    if (_pass.data)
      code += "    phOut = clamp(drawn, -3.4e38, 3.4e38);\n";
    else if (_pass.isTarget)
      code += "    phOut = clamp(drawn, 0.0, 1.0);\n";
    else
      // The site shows nothing through what is there.
      code += std::format("    drawn = clamp(drawn, 0.0, 1.0);\n{}"
                          "    phOut = vec4(drawn.rgb * drawn.a, drawn.a);\n",
                          _shader.kind == PhGlslShader::Kind::Shadertoy
                              ? "    drawn.a = 1.0;\n"
                              : "");
    return code + "}\n";
  }

  const PhGlslShader &_shader;
  const Pass &_pass;
  size_t _index;
  size_t _values;
  size_t _before;            // passes that are not the shader's own
  std::vector<Bound> _bound; // of _pass.images
};

} // namespace

bool phIsGlsl(std::string_view code) { return code.starts_with(kVersion); }

PhShaderGraphCompiler::Source phGlslSource(const std::string &text,
                                           const std::string &vertex) {
  PhShaderGraphCompiler::Source source;
  const auto fail = [&](std::string message) {
    source.issues.push_back({"", std::move(message)});
    return source;
  };
  PhGlslShader shader = PhGlslShader::read(text, vertex);
  if (!shader.error.empty())
    return fail(shader.error);
  if (shader.values.size() > Program::MaxValues)
    return fail(std::format("It has {} values; there can be {}",
                            shader.values.size(), Program::MaxValues));
  const bool picture = shader.readsPicture();
  if (shader.passes.size() + (picture ? 1 : 0) > Program::MaxPasses)
    return fail(std::format("It has {} passes; there can be {}",
                            shader.passes.size(),
                            Program::MaxPasses - (picture ? 1 : 0)));

  Program &program = source.program;
  program.shading = Program::Shading::Layer;
  program.usesTime = shader.usesTime;
  program.usesPicture = picture;
  program.tellsFrame = true;
  for (const PhGlslShader::Value &value : shader.values)
    program.values.push_back(value.parameter);
  program.textures = shader.textures;

  if (picture) {
    program.passes.push_back({.reads = {.picture = true}});
    source.passes.push_back({pictureCode(), {}});
  }
  for (size_t i = 0; i < shader.passes.size(); ++i) {
    const Pass &pass = shader.passes[i];
    PassWriter writer(shader, i, shader.values.size());
    if (writer.reads.count() > Program::maxTextures(program.shading))
      return fail(std::format("It reads {} pictures at once; there can be {}",
                              writer.reads.count(),
                              Program::maxTextures(program.shading)));
    source.passes.push_back({writer.write(), {}});
    program.passes.push_back({.shader = {},
                              .reads = std::move(writer.reads),
                              .divisor = 1,
                              .width = pass.width,
                              .height = pass.height,
                              .data = pass.data,
                              .mipmaps = pass.mipmaps,
                              .kept = pass.kept});
  }
  program.reads.passes = {program.passes.size() - 1};
  source.code = shownCode(shader.passes.back().isTarget);
  return source;
}
