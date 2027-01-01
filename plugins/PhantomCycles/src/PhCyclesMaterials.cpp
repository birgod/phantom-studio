#include "PhCyclesMaterials.hpp"

#include <math/PhHalf.hpp>
#include "PhCyclesImage.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <numbers>
#include <utility>

#include <scene/background.h>
#include <scene/image.h>
#include <scene/image_vdb.h>
#include <scene/shader_graph.h>
#include <scene/shader_nodes.h>
#include <util/colorspace.h>

namespace {
using ccl::float3;
using ccl::make_float3;
using ccl::ShaderOutput;
using Shot = PhSceneShot;
using Surface = PhSceneShot::Surface;

constexpr float kPi = std::numbers::pi_v<float>;

bool isGrey(const float3 &color, float value) {
  return color.x == value && color.y == value && color.z == value;
}
float3 towards(const float3 &from, const float3 &to, float much) {
  return from + (to - from) * much;
}

// What goes into a socket: a colour or a vector, or a number, either the same
// all over or from another node.
struct Color {
  float3 is = ccl::one_float3();
  ShaderOutput *from = nullptr;
  Color() = default;
  Color(const float3 &color) : is(color) {}
  Color(ShaderOutput *output) : from(output) {}
};
struct Number {
  float is = 1.0f;
  ShaderOutput *from = nullptr;
  Number() = default;
  Number(float number) : is(number) {}
  Number(ShaderOutput *output) : from(output) {}
};

// Puts a shader together.
class Graph {
public:
  explicit Graph(ccl::Scene &scene)
      : _scene(scene), _graph(ccl::make_unique<ccl::ShaderGraph>()) {}

  template <typename Node> Node *node() { return _graph->create_node<Node>(); }

  void into(ccl::ShaderNode *node, const char *socket, const Color &color) {
    if (color.from)
      _graph->connect(color.from, node->input(socket));
    else
      node->input(socket)->set(color.is);
  }
  void into(ccl::ShaderNode *node, const char *socket, const Number &number) {
    if (number.from)
      _graph->connect(number.from, node->input(socket));
    else
      node->input(socket)->set(number.is);
  }

  Color times(const Color &a, const Color &b) {
    if (!a.from && !b.from)
      return a.is * b.is;
    if (!a.from && isGrey(a.is, 1.0f))
      return b;
    if (!b.from && isGrey(b.is, 1.0f))
      return a;
    return together(ccl::NODE_VECTOR_MATH_MULTIPLY, a, b)->output("Vector");
  }
  // Each of its three.
  Color times(const Color &a, const Number &b) {
    if (!b.from)
      return times(a, Color(make_float3(b.is)));
    auto *scaled = node<ccl::VectorMathNode>();
    scaled->set_math_type(ccl::NODE_VECTOR_MATH_SCALE);
    into(scaled, "Vector1", a);
    into(scaled, "Scale", b);
    return scaled->output("Vector");
  }
  Number times(const Number &a, const Number &b) {
    if (!a.from && !b.from)
      return a.is * b.is;
    if (!a.from && a.is == 1.0f)
      return b;
    if (!b.from && b.is == 1.0f)
      return a;
    return number(ccl::NODE_MATH_MULTIPLY, a, b);
  }
  Number number(ccl::NodeMathType what, const Number &a, const Number &b) {
    auto *made = node<ccl::MathNode>();
    made->set_math_type(what);
    into(made, "Value1", a);
    into(made, "Value2", b);
    return made->output("Value");
  }
  Number dot(const Color &a, const Color &b) {
    return together(ccl::NODE_VECTOR_MATH_DOT_PRODUCT, a, b)->output("Value");
  }
  Color vector(const Number &x, const Number &y, const Number &z) {
    auto *made = node<ccl::CombineXYZNode>();
    into(made, "X", x);
    into(made, "Y", y);
    into(made, "Z", z);
    return made->output("Vector");
  }
  // A colour for a display as light.
  Color light(const Color &seen) {
    auto *made = node<ccl::GammaNode>();
    into(made, "Color", seen);
    into(made, "Gamma", Number(2.2f));
    return made->output("Color");
  }

  // Of the mesh; 1 where it has none.
  ccl::AttributeNode *attribute(const char *name) {
    auto *made = node<ccl::AttributeNode>();
    made->set_attribute(ccl::ustring(name));
    made->set_missing(ccl::one_float3());
    return made;
  }

  // ── Pictures ───────────────────────────────────────────────────────────────
  ccl::ImageHandle imageOf(const Shot::Map &map, PhCyclesImage::Is is,
                           ccl::ExtensionType outside) {
    ccl::ImageParams params;
    params.extension = outside;
    params.alpha_type = ccl::IMAGE_ALPHA_CHANNEL_PACKED;
    params.colorspace = ccl::u_colorspace_data;
    return _scene.image_manager->add_image(
        ccl::make_unique<PhCyclesImage>(map.picture, is), params);
  }
  // What `map` shows at `uv`, by the mesh's own when null.
  ccl::ShaderNode *read(const Shot::Map &map, PhCyclesImage::Is is,
                        ShaderOutput *uv = nullptr) {
    ccl::ExtensionType outside = ccl::EXTENSION_REPEAT;
    if (map.wrapU == PhTextureWrap::MirroredRepeat)
      outside = ccl::EXTENSION_MIRROR;
    else if (map.wrapU == PhTextureWrap::ClampToEdge &&
             map.wrapV == PhTextureWrap::ClampToEdge)
      outside = ccl::EXTENSION_EXTEND;
    auto *made = node<ccl::ImageTextureNode>();
    made->handle = imageOf(map, is, outside);
    made->set_colorspace(ccl::u_colorspace_data);
    made->set_alpha_type(ccl::IMAGE_ALPHA_CHANNEL_PACKED);
    made->set_extension(outside);
    _graph->connect(uv ? uv : placed(map.lies), made->input("Vector"));
    return made;
  }

  // The normal of what lies flat in the mesh but for these slopes.
  Color leaning(const std::vector<Shot::Map> &slopes) {
    Number x = 0.0f, z = 0.0f;
    for (const Shot::Map &map : slopes) {
      auto *split = node<ccl::SeparateColorNode>();
      into(split, "Color",
           Color(read(map, PhCyclesImage::Is::Numbers)->output("Color")));
      x = number(ccl::NODE_MATH_ADD, x, Number(split->output("Red")));
      z = number(ccl::NODE_MATH_ADD, z, Number(split->output("Green")));
    }
    auto *unit = node<ccl::VectorMathNode>();
    unit->set_math_type(ccl::NODE_VECTOR_MATH_NORMALIZE);
    into(unit, "Vector1", vector(times(x, -1.0f), 1.0f, times(z, -1.0f)));
    auto *coded = node<ccl::VectorMathNode>();
    coded->set_math_type(ccl::NODE_VECTOR_MATH_MULTIPLY_ADD);
    into(coded, "Vector1", Color(unit->output("Vector")));
    into(coded, "Vector2", Color(make_float3(0.5f)));
    into(coded, "Vector3", Color(make_float3(0.5f)));
    auto *leant = node<ccl::NormalMapNode>();
    leant->set_space(ccl::NODE_NORMAL_MAP_OBJECT);
    into(leant, "Color", Color(coded->output("Vector")));
    return leant->output("Normal");
  }

  // ── What comes out ─────────────────────────────────────────────────────────
  ShaderOutput *mixed(const Number &much, ShaderOutput *none,
                      ShaderOutput *all) {
    auto *made = node<ccl::MixClosureNode>();
    into(made, "Fac", much);
    _graph->connect(none, made->input("Closure1"));
    _graph->connect(all, made->input("Closure2"));
    return made->output("Closure");
  }
  ShaderOutput *added(ShaderOutput *one, ShaderOutput *other) {
    auto *made = node<ccl::AddClosureNode>();
    _graph->connect(one, made->input("Closure1"));
    _graph->connect(other, made->input("Closure2"));
    return made->output("Closure");
  }
  ShaderOutput *seeThrough(const Color &color) {
    auto *made = node<ccl::TransparentBsdfNode>();
    into(made, "Color", color);
    return made->output("BSDF");
  }
  ShaderOutput *glow(const Color &color, const Number &strength = 1.0f) {
    auto *made = node<ccl::EmissionNode>();
    into(made, "Color", color);
    into(made, "Strength", strength);
    return made->output("Emission");
  }
  void surface(ShaderOutput *closure) {
    _graph->connect(closure, _graph->output()->input("Surface"));
  }
  void volume(ShaderOutput *closure) {
    _graph->connect(closure, _graph->output()->input("Volume"));
  }

  void finish(ccl::Shader &shader) {
    shader.set_graph(std::move(_graph));
    shader.tag_update(&_scene);
  }

private:
  ccl::VectorMathNode *together(ccl::NodeVectorMathType what, const Color &a,
                                const Color &b) {
    auto *made = node<ccl::VectorMathNode>();
    made->set_math_type(what);
    into(made, "Vector1", a);
    into(made, "Vector2", b);
    return made;
  }
  ShaderOutput *placed(const PhUvPlacement &lies) {
    ShaderOutput *uv = attribute(lies.uvSet == 1 ? PhCyclesNames::SecondUv
                                                 : PhCyclesNames::FirstUv)
                           ->output("Vector");
    if (lies.scale == PhVector2f(1.0f, 1.0f) &&
        lies.offset == PhVector2f(0.0f, 0.0f) && lies.rotation == 0.0f)
      return uv;
    const std::array<float, 4> axes = lies.axes();
    return vector(number(ccl::NODE_MATH_ADD,
                         dot(uv, make_float3(axes[0], axes[1], 0.0f)),
                         lies.offset.x()),
                  number(ccl::NODE_MATH_ADD,
                         dot(uv, make_float3(axes[2], axes[3], 0.0f)),
                         lies.offset.y()),
                  0.0f)
        .from;
  }

  ccl::Scene &_scene;
  ccl::unique_ptr<ccl::ShaderGraph> _graph;
};

// How bright what is round it is on the whole, of its upper half.
float3 skyAbove(const Shot::Sky &sky) {
  const float3 color = phToCycles(sky.color) * sky.lights;
  if (!sky.picture)
    return color;
  const Shot::Picture &picture = *sky.picture.picture;
  float3 sum = ccl::zero_float3();
  float of = 0.0f;
  constexpr int kRows = 32, kColumns = 128;
  for (int row = 0; row < kRows; ++row) {
    // By how much of the sky it is, and as it falls on what lies flat.
    const float away = 0.5f * kPi * (float(row) + 0.5f) / float(kRows);
    const float weight = std::sin(away) * std::cos(away);
    const int y =
        std::min(picture.height * row / (2 * kRows), picture.height - 1);
    for (int column = 0; column < kColumns; ++column) {
      const int x = picture.width * column / kColumns;
      const size_t at = size_t(y) * size_t(picture.width) + size_t(x);
      std::array<float, 3> seen{};
      if (picture.isLight) {
        std::array<uint16_t, 4> halves;
        std::memcpy(halves.data(), picture.pixels.data() + at * 8, 8);
        for (size_t k = 0; k < 3; ++k)
          seen[k] = phHalfToFloat(halves[k]);
      } else {
        for (size_t k = 0; k < 3; ++k)
          seen[k] = std::pow(float(picture.pixels[at * 4 + k]) / 255.0f, 2.2f);
      }
      sum += make_float3(seen[0], seen[1], seen[2]) * weight;
      of += weight;
    }
  }
  return color * sum / of;
}
} // namespace

PhCyclesMaterials::PhCyclesMaterials(const PhSceneShot &shot, ccl::Scene &scene)
    : _shot(shot), _scene(scene), _intoWater(ccl::zero_float3()) {
  if (std::none_of(shot.surfaces.begin(), shot.surfaces.end(),
                   [](const Surface &surface) { return surface.isWater; }))
    return;
  _intoWater = skyAbove(shot.sky);
  for (const Shot::Light &light : shot.lights)
    if (light.light.kind == PhLightKind::Directional)
      _intoWater += phToCycles(light.light.color) * light.light.intensity *
                    std::max(-light.light.direction.y(), 0.0f) / kPi;
}

// ── Surfaces ─────────────────────────────────────────────────────────────────

ccl::Shader *PhCyclesMaterials::surface(int which, bool hasVertexColors,
                                        bool hasPlaceColors) {
  ccl::Shader *&shader =
      _surfaces[std::tuple(which, hasVertexColors, hasPlaceColors)];
  if (shader)
    return shader;
  shader = _scene.create_node<ccl::Shader>();
  const Surface &from = _shot.surfaces[size_t(which)];
  Graph graph(_scene);

  if (from.kind == Surface::Kind::Holdout) {
    graph.surface(graph.node<ccl::HoldoutNode>()->output("Holdout"));
    graph.finish(*shader);
    return shader;
  }

  // The colours and the opacity that are not the surface's own.
  Color tint;
  Number open;
  // Water has its own in them: where it is open, and where it only ends.
  if (hasVertexColors && !from.isWater) {
    auto *colors = graph.attribute(PhCyclesNames::Color);
    tint = colors->output("Color");
    open = colors->output("Alpha");
  }
  if (hasPlaceColors) {
    auto *object = graph.node<ccl::ObjectInfoNode>();
    tint = graph.times(tint, Color(object->output("Color")));
    open = graph.times(open, Number(object->output("Alpha")));
  }

  const auto colorOf = [&](PhPbrMap map) {
    return from.map(map)
               ? Color(graph.read(from.map(map), PhCyclesImage::Is::Color)
                           ->output("Color"))
               : Color();
  };
  const auto splitOf = [&](PhPbrMap map) -> ccl::ShaderNode * {
    if (!from.map(map))
      return nullptr;
    auto *split = graph.node<ccl::SeparateColorNode>();
    graph.into(split, "Color",
               Color(graph.read(from.map(map), PhCyclesImage::Is::Numbers)
                         ->output("Color")));
    return split;
  };

  ccl::ShaderNode *base = nullptr;
  const PhPbrMap drawn = from.kind == Surface::Kind::Glowing
                             ? PhPbrMap::EmissionColor
                             : PhPbrMap::BaseColor;
  if (from.map(drawn))
    base = graph.read(from.map(drawn), PhCyclesImage::Is::Color);
  Number alpha = graph.times(Number(from.baseColor.a), open);
  if (base)
    alpha = graph.times(alpha, Number(base->output("Alpha")));
  const bool isCut = from.alphaCutoff > 0.0f;
  const bool hasAlpha = isCut || from.isBlended || from.addsLight;
  if (isCut)
    alpha = graph.number(ccl::NODE_MATH_GREATER_THAN, alpha, from.alphaCutoff);

  ShaderOutput *out = nullptr;
  // Whether the light goes through it to what it would else shade.
  bool letsLight = hasAlpha;

  if (from.kind == Surface::Kind::Glowing) {
    Color glows = phToCycles(from.emission);
    if (base)
      glows = graph.times(glows, Color(base->output("Color")));
    if (tint.from)
      glows = graph.times(glows, graph.light(tint));
    if (from.addsLight)
      out = graph.added(graph.glow(graph.times(glows, alpha)),
                        graph.seeThrough(ccl::one_float3()));
    else if (hasAlpha)
      out = graph.mixed(alpha, graph.seeThrough(ccl::one_float3()),
                        graph.glow(glows));
    else
      out = graph.glow(glows);
  } else {
    auto *made = graph.node<ccl::PrincipledBsdfNode>();
    Color color = phToCycles(from.baseColor);
    if (base)
      color = graph.times(color, Color(base->output("Color")));
    color = graph.times(color, tint);
    // It has one colour for all: what is seen through goes by that of the
    // glass, and what light goes into by that of its inside.
    const float inside = std::max(from.transmissionWeight, 0.0f);
    const float skin = from.subsurfaceWeight * (1.0f - inside);
    const float3 glass = from.transmissionDepth > 0.0f && !from.isThin
                             ? ccl::one_float3()
                             : phToCycles(from.transmissionColor);
    const auto into = [&](const Color &to, float much) {
      if (much <= 0.0f)
        return;
      if (!color.from && !to.from) {
        color = towards(color.is, to.is, much);
        return;
      }
      auto *mix = graph.node<ccl::MixColorNode>();
      graph.into(mix, "Factor", Number(much));
      graph.into(mix, "A", color);
      graph.into(mix, "B", to);
      color = mix->output("Result");
    };
    into(phToCycles(from.subsurfaceColor), skin);
    into(glass, inside);
    graph.into(made, "Base Color", color);

    Number roughness = from.specularRoughness, metalness = from.metalness;
    if (auto *split = splitOf(PhPbrMap::MetalnessRoughness)) {
      roughness = graph.times(roughness, Number(split->output("Green")));
      metalness = graph.times(metalness, Number(split->output("Blue")));
    }
    graph.into(made, "Roughness", roughness);
    graph.into(made, "Metallic", metalness);
    graph.into(made, "IOR", Number(from.specularIor));
    // Half is all there is of it by its index.
    graph.into(made, "Specular IOR Level", Number(0.5f * from.specularWeight));
    graph.into(made, "Specular Tint", Color(phToCycles(from.specularColor)));
    graph.into(made, "Diffuse Roughness", Number(from.baseDiffuseRoughness));
    made->set_thin_wall(from.isThin ? 1 : 0);

    const auto normal = [&](PhPbrMap map, const char *along,
                            const char *socket) {
      if (!from.map(map))
        return;
      auto *leant = graph.node<ccl::NormalMapNode>();
      leant->set_space(ccl::NODE_NORMAL_MAP_TANGENT);
      leant->set_base(ccl::NODE_NORMAL_MAP_BASE_DISPLACED);
      leant->set_attribute(ccl::ustring(along));
      graph.into(leant, "Color",
                 Color(graph.read(from.map(map), PhCyclesImage::Is::Normals)
                           ->output("Color")));
      graph.into(made, socket, Color(leant->output("Normal")));
    };
    normal(PhPbrMap::Normal, PhCyclesNames::Normal, "Normal");
    if (!from.slopes.empty())
      graph.into(made, "Normal", graph.leaning(from.slopes));

    if (from.anisotropy > 0.0f) {
      graph.into(made, "Anisotropic", Number(from.anisotropy));
      auto *brushed = graph.node<ccl::TangentNode>();
      brushed->set_direction_type(ccl::NODE_TANGENT_UVMAP);
      brushed->set_attribute(ccl::ustring(PhCyclesNames::Brushed));
      graph.into(made, "Tangent", Color(brushed->output("Tangent")));
    }
    if (from.coatWeight > 0.0f) {
      Number weight = from.coatWeight, rough = from.coatRoughness;
      if (auto *split = splitOf(PhPbrMap::CoatWeight))
        weight = graph.times(weight, Number(split->output("Red")));
      if (auto *split = splitOf(PhPbrMap::CoatRoughness))
        rough = graph.times(rough, Number(split->output("Green")));
      graph.into(made, "Coat Weight", weight);
      graph.into(made, "Coat Roughness", rough);
      graph.into(made, "Coat IOR", Number(from.coatIor));
      graph.into(made, "Coat Tint", Color(phToCycles(from.coatColor)));
      normal(PhPbrMap::CoatNormal, PhCyclesNames::CoatNormal, "Coat Normal");
    }
    if (from.fuzzWeight > 0.0f) {
      graph.into(made, "Sheen Weight", Number(from.fuzzWeight));
      graph.into(made, "Sheen Tint",
                 graph.times(Color(phToCycles(from.fuzzColor)),
                             colorOf(PhPbrMap::FuzzColor)));
      Number rough = from.fuzzRoughness;
      if (from.map(PhPbrMap::FuzzRoughness))
        rough = graph.times(rough,
                            Number(graph
                                       .read(from.map(PhPbrMap::FuzzRoughness),
                                             PhCyclesImage::Is::Numbers)
                                       ->output("Alpha")));
      graph.into(made, "Sheen Roughness", rough);
    }
    if (skin > 0.0f) {
      graph.into(made, "Subsurface Weight", Number(from.subsurfaceWeight));
      graph.into(made, "Subsurface Radius",
                 Color(phToCycles(from.subsurfaceRadius)));
      graph.into(made, "Subsurface Scale", Number(1.0f));
      graph.into(made, "Subsurface IOR", Number(from.specularIor));
      graph.into(made, "Subsurface Anisotropy",
                 Number(from.subsurfaceAnisotropy));
    }
    if (from.thinFilmThickness > 0.0f) {
      // In nanometres.
      graph.into(made, "Thin Film Thickness",
                 Number(from.thinFilmThickness * 1000.0f));
      graph.into(made, "Thin Film IOR", Number(from.thinFilmIor));
    }
    if (from.emission.r > 0.0f || from.emission.g > 0.0f ||
        from.emission.b > 0.0f) {
      graph.into(made, "Emission Color",
                 graph.times(Color(phToCycles(from.emission)),
                             colorOf(PhPbrMap::EmissionColor)));
      graph.into(made, "Emission Strength", Number(1.0f));
    }
    if (hasAlpha)
      graph.into(made, "Alpha", alpha);
    out = made->output("BSDF");
    // What it lets through of what is behind it, it does not get back.
    if (from.addsLight)
      out = graph.added(out, graph.seeThrough(graph.times(Color(), alpha)));

    if (inside > 0.0f) {
      graph.into(made, "Transmission Weight", Number(inside));
      // A lamp behind glass is a point that no bent ray finds: it shines
      // through as if nothing were bent, tinted.
      auto *path = graph.node<ccl::LightPathNode>();
      out = graph.mixed(
          graph.times(Number(path->output("Is Shadow Ray")), inside), out,
          graph.seeThrough(glass));
      letsLight = true;
      if (!from.isThin && from.transmissionDepth > 0.0f) {
        const float3 kept = from.isWater ? phToCycles(from.waterColor)
                                         : phToCycles(from.transmissionColor);
        // Of water, as the engine has it: the colour is of what goes furthest,
        // of which a depth leaves six tenths.
        const float most =
            from.isWater ? std::max({kept.x, kept.y, kept.z, 1e-4f}) : 1.0f;
        const float left = from.isWater ? 0.6f : 1.0f;
        const auto lost = [&](float value) {
          return -std::log(std::clamp(value / most,
                                      from.isWater ? 0.02f : 1e-4f, 1.0f) *
                           left) /
                 from.transmissionDepth;
        };
        const float3 takes =
            make_float3(lost(kept.x), lost(kept.y), lost(kept.z));
        auto *filled = graph.node<ccl::VolumeCoefficientsNode>();
        filled->set_scatter_coeffs(ccl::zero_float3());
        filled->set_absorption_coeffs(takes);
        // What comes back out of deep water, without a ray for it: as much as
        // a surface of its colour would give back.
        filled->set_emission_coeffs(from.isWater ? takes * kept * _intoWater
                                                 : ccl::zero_float3());
        graph.volume(filled->output("Volume"));
      }
    }
  }

  if (from.isWater && hasVertexColors)
    out = graph.mixed(
        Number(graph.attribute(PhCyclesNames::Color)->output("Fac")),
        graph.seeThrough(ccl::one_float3()), out);
  // From behind, one with a single side is not there for the eye.
  if (!from.isDoubleSided && from.transmissionWeight <= 0.0f) {
    auto *geometry = graph.node<ccl::GeometryNode>();
    auto *path = graph.node<ccl::LightPathNode>();
    out = graph.mixed(graph.times(Number(geometry->output("Backfacing")),
                                  Number(path->output("Is Camera Ray"))),
                      out, graph.seeThrough(ccl::one_float3()));
  }
  graph.surface(out);
  shader->set_use_transparent_shadow(letsLight);
  graph.finish(*shader);
  return shader;
}

// ── Fur, smoke ───────────────────────────────────────────────────────────────

ccl::Shader *PhCyclesMaterials::strands(const Shot::Strands &strands) {
  auto *shader = _scene.create_node<ccl::Shader>();
  Graph graph(_scene);
  auto *made = graph.node<ccl::PrincipledHairBsdfNode>();
  made->set_model(ccl::NODE_PRINCIPLED_HAIR_CHIANG);
  made->set_parametrization(ccl::NODE_PRINCIPLED_HAIR_REFLECTANCE);
  graph.into(made, "Color",
             Color(graph.attribute(PhCyclesNames::Strand)->output("Color")));
  const PhFurMaterial3d::Look &look = strands.look;
  graph.into(made, "Roughness", Number(std::max(look.roughness, 0.02f)));
  graph.into(made, "Radial Roughness",
             Number(std::max(look.roughnessAround, 0.02f)));
  graph.into(made, "IOR", Number(look.ior));
  graph.into(made, "Offset", Number(look.cuticleAngle * kPi / 180.0f));
  graph.into(made, "R lobe",
             Number((look.sheen.r + look.sheen.g + look.sheen.b) / 3.0f));
  graph.surface(made->output("BSDF"));
  graph.finish(*shader);
  return shader;
}

ccl::Shader *PhCyclesMaterials::smoke(const Shot::Smoke &smoke) {
  auto *shader = _scene.create_node<ccl::Shader>();
  Graph graph(_scene);
  auto *made = graph.node<ccl::VolumeCoefficientsNode>();
  const auto grid = [&](const char *name) {
    auto *node = graph.attribute(name);
    node->set_missing(ccl::zero_float3());
    return node->output("Color");
  };
  graph.into(made, "Scatter Coefficients", Color(grid("ph_scatter")));
  graph.into(made, "Absorption Coefficients", Color(grid("ph_absorb")));
  graph.into(made, "Emission Coefficients",
             smoke.heat.empty() ? Color(ccl::zero_float3())
                                : Color(grid("ph_flame")));
  graph.volume(made->output("Volume"));
  graph.finish(*shader);
  return shader;
}

// ── Lights, the sky ──────────────────────────────────────────────────────────

ccl::Shader *PhCyclesMaterials::light(const Shot::Map &picture) {
  if (!picture && _plainLight)
    return _plainLight;
  auto *shader = _scene.create_node<ccl::Shader>();
  Graph graph(_scene);
  Color color;
  if (picture) {
    // Upright from the side it shines to, where `halfAcross` goes to the left.
    auto *split = graph.node<ccl::SeparateXYZNode>();
    graph.into(split, "Vector",
               Color(graph.node<ccl::GeometryNode>()->output("Parametric")));
    const auto other = [&](const char *axis) {
      return graph.number(ccl::NODE_MATH_SUBTRACT, 1.0f,
                          Number(split->output(axis)));
    };
    color = graph
                .read(picture, PhCyclesImage::Is::Color,
                      graph.vector(other("X"), other("Y"), 0.0f).from)
                ->output("Color");
  } else {
    _plainLight = shader;
  }
  graph.surface(graph.glow(color));
  graph.finish(*shader);
  return shader;
}

void PhCyclesMaterials::sky() {
  const Shot::Sky &sky = _shot.sky;
  Graph graph(_scene);
  Color color = phToCycles(sky.color);
  if (sky.picture) {
    // The way out, as the picture's layout has it in Cycles: z up and its
    // middle along x; and its rows from the other end.
    auto *way = graph.node<ccl::TextureCoordinateNode>();
    const Color out = way->output("Generated");
    const float s = std::sin(sky.turned), c = std::cos(sky.turned);
    const Color turned =
        graph.vector(graph.dot(out, make_float3(s, 0.0f, -c)),
                     graph.dot(out, make_float3(c, 0.0f, s)),
                     graph.dot(out, make_float3(0.0f, -1.0f, 0.0f)));
    auto *picture = graph.node<ccl::EnvironmentTextureNode>();
    picture->handle = graph.imageOf(sky.picture, PhCyclesImage::Is::Color,
                                    ccl::EXTENSION_REPEAT);
    picture->set_colorspace(ccl::u_colorspace_data);
    picture->set_alpha_type(ccl::IMAGE_ALPHA_CHANNEL_PACKED);
    graph.into(picture, "Vector", turned);
    color = graph.times(color, Color(picture->output("Color")));
  }
  auto *made = graph.node<ccl::BackgroundNode>();
  graph.into(made, "Color", color);
  Number strength = sky.lights;
  if (sky.isSeen && sky.lights != 1.0f) {
    // As bright as it is where it is looked at.
    auto *path = graph.node<ccl::LightPathNode>();
    strength = graph.number(
        ccl::NODE_MATH_ADD, sky.lights,
        graph.times(Number(path->output("Is Camera Ray")), 1.0f - sky.lights));
  }
  graph.into(made, "Strength", strength);
  graph.surface(made->output("Background"));
  graph.finish(*_scene.default_background);
}
