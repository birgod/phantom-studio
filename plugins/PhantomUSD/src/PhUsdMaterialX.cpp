#include "PhUsdMaterialX.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string_view>

#include <pxr/usd/usd/attribute.h>

using namespace pxr;

namespace {

// Longer chains than this are loops.
constexpr int kDeepest = 32;

PhUsdInput valued(const GfVec4f &value) {
  PhUsdInput input;
  input.value = value;
  return input;
}

GfVec4f times4(const GfVec4f &a, const GfVec4f &b) { return GfCompMult(a, b); }

// "multiply" of "ND_multiply_color3FA"; what names a definition of glTF's or
// USD's is two words of it.
std::string kindOf(const std::string &id) {
  std::string_view rest = id;
  rest.remove_prefix(3);
  size_t end = rest.find('_');
  if (rest.starts_with("gltf_") && end != std::string_view::npos)
    end = rest.find('_', end + 1);
  return std::string(rest.substr(0, end));
}

// The channel an output of a separate node is, or a letter names.
int channelOf(const std::string &output) {
  if (output.empty())
    return 0;
  const std::string_view names = "rgbaxyzw";
  const size_t at = names.find(output.back());
  return at == std::string_view::npos ? 0 : static_cast<int>(at % 4);
}

// A surface that says how much light its fibres send as a colour alone.
void setFuzz(PhUsdShaded &made, const PhColor &color) {
  const float most = std::max({color.r, color.g, color.b});
  if (most <= 0.0f)
    return;
  made.fuzzWeight = most;
  made.fuzzColor =
      PhColor(color.r / most, color.g / most, color.b / most, 1.0f);
}

// The square of its roughness; of the middle one where a texture has it.
float squaredRoughness(const PhUsdShaded &made) {
  const float roughness =
      made.roughness.isValue() ? made.roughness.number(0.5f) : 0.5f;
  return std::max(roughness * roughness, 0.0009f);
}

// Of one that says its roughness each way otherwise than OpenPBR does: the
// squares of them, `along` the greater.
void setStretch(PhUsdShaded &made, float along, float across) {
  made.anisotropy = 1.0f - across / along;
  if (made.roughness.isValue())
    made.roughness = valued(
        GfVec4f(std::pow((along * along + across * across) / 2.0f, 0.25f)));
}

} // namespace

void PhUsdMaterialX::lose(const std::string &what) {
  if (std::ranges::find(_unread, what) == _unread.end())
    _unread.push_back(what);
}

std::optional<PhUsdShaded> PhUsdMaterialX::read(const UsdShadeShader &shader) {
  TfToken token;
  if (!shader || !shader.GetShaderId(&token))
    return std::nullopt;
  const std::string &id = token.GetString();
  _unread.clear();
  _missing.clear();
  const GfVec4f none(0.0f);
  const GfVec4f one(1.0f);
  const PhColor white(1.0f, 1.0f, 1.0f, 1.0f);
  const auto in = [&](const char *name, const GfVec4f &fallback) {
    return input(shader, name, fallback);
  };
  const auto misses = [&](const char *name, const char *what) {
    const PhUsdInput weight = in(name, none);
    if (!weight.isValue() || weight.number(0.0f) > 0.0f)
      _missing.emplace_back(what);
  };

  PhUsdShaded made;
  const auto coat = [&](const char *weight, const char *roughness, float smooth,
                        const char *normal) {
    const auto part = [&](const char *name, float fallback) {
      const PhUsdInput given = in(name, GfVec4f(fallback));
      if (!given.isValue() && !given.texture)
        _missing.push_back(std::string("a primvar for ") + name);
      return given;
    };
    made.coatWeight = part(weight, 0.0f);
    made.coatRoughness = part(roughness, smooth);
    if (normal && (made.coatWeight.texture || made.coatWeight.number(0) > 0.0f))
      made.coatNormal = in(normal, none);
  };
  made.occlusion = valued(one);
  made.normal = in("normal", none);
  if (id.starts_with("ND_open_pbr_surface")) {
    made.color = times(in("base_color", GfVec4f(0.8f)), in("base_weight", one));
    made.metalness = in("base_metalness", none);
    made.roughness = in("specular_roughness", GfVec4f(0.3f));
    made.diffuseRoughness = number(shader, "base_diffuse_roughness", 0.0f);
    made.specularWeight = number(shader, "specular_weight", 1.0f);
    made.specularColor = color(shader, "specular_color", white);
    made.ior = number(shader, "specular_ior", 1.5f);
    coat("coat_weight", "coat_roughness", 0.0f, "geometry_coat_normal");
    made.coatIor = number(shader, "coat_ior", 1.6f);
    made.emission = in("emission_color", one);
    made.luminance = number(shader, "emission_luminance", 0.0f);
    made.opacity = in("geometry_opacity", one);
    made.normal = in("geometry_normal", none);
    made.thin = number(shader, "geometry_thin_walled", 0.0f) != 0.0f;
    misses("transmission_weight", "transmission");
    misses("subsurface_weight", "subsurface scattering");
    made.fuzzWeight = number(shader, "fuzz_weight", 0.0f);
    made.fuzzColor = color(shader, "fuzz_color", white);
    made.fuzzRoughness = number(shader, "fuzz_roughness", 0.5f);
    made.anisotropy = number(shader, "specular_roughness_anisotropy", 0.0f);
  } else if (id.starts_with("ND_standard_surface")) {
    const bool old = id.ends_with("_100");
    made.color = times(in("base_color", GfVec4f(old ? 1.0f : 0.8f)),
                       in("base", GfVec4f(old ? 0.8f : 1.0f)));
    made.metalness = in("metalness", none);
    made.roughness = in("specular_roughness", GfVec4f(0.2f));
    made.diffuseRoughness = number(shader, "diffuse_roughness", 0.0f);
    made.specularWeight = number(shader, "specular", 1.0f);
    made.specularColor = color(shader, "specular_color", white);
    made.ior = number(shader, "specular_IOR", 1.5f);
    coat("coat", "coat_roughness", 0.1f, "coat_normal");
    made.coatIor = number(shader, "coat_IOR", 1.5f);
    made.emission = in("emission_color", one);
    made.luminance = number(shader, "emission", 0.0f);
    made.opacity = in("opacity", one);
    made.thin = number(shader, "thin_walled", 0.0f) != 0.0f;
    misses("transmission", "transmission");
    misses("subsurface", "subsurface scattering");
    made.fuzzWeight = number(shader, "sheen", 0.0f);
    made.fuzzColor = color(shader, "sheen_color", white);
    made.fuzzRoughness = number(shader, "sheen_roughness", 0.3f);
    if (const float much = number(shader, "specular_anisotropy", 0.0f);
        much > 0.0f) {
      const float rough = squaredRoughness(made);
      const float aspect = std::sqrt(1.0f - std::min(much, 0.98f));
      setStretch(made, std::min(rough / aspect, 1.0f), rough * aspect);
      // MaterialX turns clockwise.
      made.tangentRotation =
          number(shader, "specular_rotation", 0.0f) * -360.0f;
    }
  } else if (id.starts_with("ND_gltf_pbr")) {
    made.color = in("base_color", one);
    made.metalness = in("metallic", one);
    made.roughness = in("roughness", one);
    made.occlusion = in("occlusion", one);
    made.specularWeight = number(shader, "specular", 1.0f);
    made.specularColor = color(shader, "specular_color", white);
    made.ior = number(shader, "ior", 1.5f);
    coat("clearcoat", "clearcoat_roughness", 0.0f, "clearcoat_normal");
    made.emission = in("emissive", none);
    made.luminance = number(shader, "emissive_strength", 1.0f);
    // 0 opaque, 1 cut out, 2 seen through.
    const int mode = static_cast<int>(number(shader, "alpha_mode", 0.0f));
    made.opacity = mode == 0 ? valued(one) : in("alpha", one);
    if (mode == 1)
      made.cutoff = number(shader, "alpha_cutoff", 0.5f);
    misses("transmission", "transmission");
    setFuzz(made, color(shader, "sheen_color", {0.0f, 0.0f, 0.0f, 1.0f}));
    made.fuzzRoughness = number(shader, "sheen_roughness", 0.0f);
    if (const float much = number(shader, "anisotropy_strength", 0.0f);
        much > 0.0f) {
      const float rough = squaredRoughness(made);
      setStretch(made, std::lerp(rough, 1.0f, std::min(much * much, 1.0f)),
                 rough);
      made.tangentRotation = number(shader, "anisotropy_rotation", 0.0f) *
                             180.0f / std::numbers::pi_v<float>;
    }
  } else if (id.starts_with("ND_UsdPreviewSurface")) {
    made.color = in("diffuseColor", GfVec4f(0.18f));
    made.metalness = in("metallic", none);
    made.roughness = in("roughness", GfVec4f(0.5f));
    made.occlusion = in("occlusion", one);
    made.opacity = in("opacity", one);
    made.cutoff = number(shader, "opacityThreshold", 0.0f);
    made.emission = in("emissiveColor", none);
    made.ior = number(shader, "ior", 1.5f);
    coat("clearcoat", "clearcoatRoughness", 0.01f, nullptr);
    made.isCoatAsBelow = true;
    if (number(shader, "useSpecularWorkflow", 0.0f) != 0.0f)
      made.head = color(shader, "specularColor", {0.0f, 0.0f, 0.0f, 1.0f});
  } else {
    return std::nullopt;
  }
  made.unread = std::move(_unread);
  made.missing = std::move(_missing);
  return made;
}

float PhUsdMaterialX::number(const UsdShadeShader &shader, const char *name,
                             float fallback) {
  const PhUsdInput given = input(shader, name, GfVec4f(fallback));
  if (!given.isValue())
    _missing.push_back(std::string("a texture for ") + name);
  return given.number(fallback);
}

PhColor PhUsdMaterialX::color(const UsdShadeShader &shader, const char *name,
                              const PhColor &fallback) {
  const PhUsdInput given = input(
      shader, name, GfVec4f(fallback.r, fallback.g, fallback.b, fallback.a));
  if (!given.isValue())
    _missing.push_back(std::string("a texture for ") + name);
  return given.color(fallback);
}

PhUsdInput PhUsdMaterialX::input(const UsdShadeShader &shader, const char *name,
                                 const GfVec4f &fallback, int depth) {
  TfToken id;
  PhUsdInput input;
  if (const UsdShadeShader feeding = phUsdFeeding(shader, name, &id)) {
    if (depth > kDeepest || !id.GetString().starts_with("ND_"))
      lose(id.GetString());
    else
      input = node(feeding, id.GetString(),
                   phUsdSource(shader, name).GetBaseName().GetString(), depth);
  } else {
    input.value = phUsdNumbers(phUsdConstant(shader, name, _time));
  }
  if (input.isValue() && !input.value)
    input.value = fallback;
  return input;
}

PhUsdInput PhUsdMaterialX::node(const UsdShadeShader &shader,
                                const std::string &id,
                                const std::string &output, int depth) {
  const GfVec4f none(0.0f);
  const GfVec4f one(1.0f);
  const std::string kind = kindOf(id);
  const auto in = [&](const char *name, const GfVec4f &fallback) {
    return input(shader, name, fallback, depth + 1);
  };
  const auto minus = [&](PhUsdInput a) {
    return times(std::move(a), valued(GfVec4f(-1.0f)));
  };
  const auto over = [&](PhUsdInput a) {
    if (!a.isValue()) {
      lose(kind + " by a texture");
      return valued(GfVec4f(1.0f));
    }
    GfVec4f value = a.value.value_or(GfVec4f(1.0f));
    for (int i = 0; i < 4; ++i)
      value[i] = value[i] != 0.0f ? 1.0f / value[i] : 0.0f;
    return valued(value);
  };

  if (kind == "constant")
    return in("value", none);
  if (kind == "dot" || kind == "convert")
    return in("in", none);
  if (kind == "image" || kind == "tiledimage" || kind == "UsdUVTexture" ||
      kind == "gltf_image" || kind == "gltf_colorimage" ||
      kind == "gltf_normalmap")
    return image(shader, kind, id, output, depth);
  if (kind == "geomcolor") {
    PhUsdInput color;
    color.primvar = TfToken("displayColor");
    return color;
  }
  if (kind == "geompropvalue" || kind == "UsdPrimvarReader") {
    PhUsdInput read;
    const bool own = kind == "geompropvalue";
    read.primvar = TfToken(
        phUsdText(phUsdConstant(shader, own ? "geomprop" : "varname", _time)));
    read.value = phUsdNumbers(
        phUsdConstant(shader, own ? "default" : "fallback", _time));
    return read;
  }
  if (kind == "multiply")
    return times(in("in1", none), in("in2", one));
  if (kind == "divide")
    return times(in("in1", none), over(in("in2", one)));
  if (kind == "add")
    return plus(in("in1", none), in("in2", none));
  if (kind == "subtract")
    return plus(in("in1", none), minus(in("in2", none)));
  if (kind == "invert")
    return plus(minus(in("in", none)), in("amount", one));
  if (kind == "mix") {
    const PhUsdInput mix = in("mix", none);
    PhUsdInput front = in("fg", none);
    PhUsdInput back = in("bg", none);
    if (!mix.isValue() && (!front.isValue() || !back.isValue())) {
      lose("mix by a texture");
      return back;
    }
    // Between two values by a texture, or between anything by a value.
    if (!mix.isValue())
      return plus(times(mix, plus(front, minus(back))), back);
    return plus(times(std::move(front), mix),
                times(std::move(back), plus(minus(mix), valued(one))));
  }
  if (kind == "remap" || kind == "range") {
    if (kind == "range" && in("gamma", one).number(1.0f) != 1.0f)
      lose("range with a gamma");
    const PhUsdInput low = in("inlow", none);
    const PhUsdInput outLow = in("outlow", none);
    PhUsdInput part = times(plus(in("in", none), minus(low)),
                            over(plus(in("inhigh", one), minus(low))));
    return plus(times(std::move(part), plus(in("outhigh", one), minus(outLow))),
                outLow);
  }
  if (kind == "clamp") {
    PhUsdInput clamped = in("in", none);
    const GfVec4f low = in("low", none).value.value_or(none);
    const GfVec4f high = in("high", one).value.value_or(one);
    if (clamped.isValue()) {
      for (int i = 0; i < 4; ++i)
        (*clamped.value)[i] =
            std::min(std::max((*clamped.value)[i], low[i]), high[i]);
    } else if (low[0] > 0.0f || high[0] < 1.0f) {
      // Between 0 and 1 a texture is by itself.
      lose("clamp of a texture");
    }
    return clamped;
  }
  if (kind == "power") {
    PhUsdInput base = in("in1", none);
    const PhUsdInput exponent = in("in2", one);
    if (!base.isValue() || !exponent.isValue()) {
      if (!exponent.isValue() || exponent.number(1.0f) != 1.0f)
        lose("power of a texture");
      return base;
    }
    for (int i = 0; i < 4; ++i)
      (*base.value)[i] =
          std::pow(std::max((*base.value)[i], 0.0f), (*exponent.value)[i]);
    return base;
  }
  if (kind == "luminance") {
    PhUsdInput grey = in("in", none);
    if (!grey.isValue()) {
      lose("luminance of a texture");
      return grey;
    }
    const GfVec4f weights =
        in("lumacoeffs", GfVec4f(0.2722287f, 0.6740818f, 0.0536895f, 0.0f))
            .value.value_or(none);
    const GfVec4f &v = *grey.value;
    return valued(
        GfVec4f(v[0] * weights[0] + v[1] * weights[1] + v[2] * weights[2]));
  }
  if (kind == "extract" || kind.starts_with("separate")) {
    PhUsdInput whole = in("in", none);
    const int at =
        kind == "extract"
            ? std::clamp(static_cast<int>(in("index", none).number(0.0f)), 0, 3)
            : channelOf(output);
    if (whole.texture)
      whole.texture->take(at);
    else if (whole.isValue())
      whole.value = GfVec4f((*whole.value)[at]);
    else
      lose(kind + " of a primvar");
    return whole;
  }
  if (kind == "swizzle") {
    const PhUsdInput whole = in("in", none);
    std::string channels = phUsdText(phUsdConstant(shader, "channels", _time));
    if (channels.empty() || channels.size() > 4) {
      lose(kind);
      return whole;
    }
    std::vector<PhUsdInput> parts;
    for (const char channel : channels) {
      PhUsdInput part = whole;
      if (channel == '0' || channel == '1')
        part = valued(GfVec4f(channel == '1' ? 1.0f : 0.0f));
      else if (part.texture)
        part.texture->take(channelOf(std::string(1, channel)));
      else if (part.value)
        part.value = GfVec4f((*part.value)[channelOf(std::string(1, channel))]);
      parts.push_back(std::move(part));
    }
    return combined(parts);
  }
  if (kind == "combine2" && id.starts_with("ND_combine2_color4")) {
    // A colour and its alpha.
    const PhUsdInput color = in("in1", none);
    std::vector<PhUsdInput> parts;
    for (int i = 0; i < 3; ++i) {
      PhUsdInput part = color;
      if (part.texture)
        part.texture->take(i);
      else if (part.value)
        part.value = GfVec4f((*part.value)[i]);
      parts.push_back(std::move(part));
    }
    parts.push_back(in("in2", none));
    return combined(parts);
  }
  if (kind == "combine2" || kind == "combine3" || kind == "combine4") {
    static constexpr const char *kNames[] = {"in1", "in2", "in3", "in4"};
    std::vector<PhUsdInput> parts;
    for (int i = 0; i < kind.back() - '0'; ++i)
      parts.push_back(in(kNames[i], none));
    return combined(parts);
  }
  if (kind == "normalmap") {
    PhUsdInput normal = in("in", GfVec4f(0.5f, 0.5f, 1.0f, 1.0f));
    if (!normal.texture)
      return {};
    if (phUsdText(phUsdConstant(shader, "space", _time)) == "object") {
      lose("normalmap in the object's space");
      return {};
    }
    // From [0, 1] to [-1, 1], then flatter or steeper.
    const PhUsdInput depths = in("scale", one);
    const GfVec4f by = depths.value.value_or(one);
    PhUsdTexture &texture = *normal.texture;
    for (int i = 0; i < 3; ++i) {
      const float factor = i < 2 ? by[i] : 1.0f;
      texture.scale[i] *= 2.0f * factor;
      texture.bias[i] = (texture.bias[i] * 2.0f - 1.0f) * factor;
    }
    return normal;
  }
  lose(kind);
  return {};
}

PhUsdInput PhUsdMaterialX::image(const UsdShadeShader &shader,
                                 const std::string &kind, const std::string &id,
                                 const std::string &output, int depth) {
  const auto constant = [&](const char *name, float fallback) {
    const GfVec4f v = phUsdNumbers(phUsdConstant(shader, name, _time))
                          .value_or(GfVec4f(fallback));
    return Eigen::Vector2f(v[0], v[1]);
  };
  PhUsdTexture texture;
  if (kind == "UsdUVTexture") {
    texture = phUsdUvTexture(shader, output, _time);
  } else {
    texture.fallback = phUsdNumbers(phUsdConstant(shader, "default", _time));
    // Without a space of its own a colour is as pictures have them, and
    // anything else a number.
    const bool isColor =
        id.find("_color") != std::string::npos || kind == "gltf_colorimage";
    texture.colorSpace = isColor ? "auto" : "raw";
    if (const UsdAttribute file = phUsdSource(shader, "file"); file)
      if (const std::string space = file.GetColorSpace().GetString();
          !space.empty())
        texture.colorSpace =
            space.starts_with("srgb") || space.starts_with("sRGB") ||
                    space.starts_with("g22") || space.starts_with("gamma22")
                ? "sRGB"
                : "raw";
    // Laid out here, then by what comes before.
    Eigen::Affine2f step = Eigen::Affine2f::Identity();
    if (kind == "tiledimage") {
      const Eigen::Vector2f real =
          constant("realworldtilesize", 1.0f)
              .cwiseQuotient(constant("realworldimagesize", 1.0f));
      step.scale(real);
      step.translate(-constant("uvoffset", 0.0f));
      step.scale(constant("uvtiling", 1.0f));
    } else {
      texture.wrapU =
          phUsdWrap(phUsdText(phUsdConstant(shader, "uaddressmode", _time)));
      texture.wrapV =
          phUsdWrap(phUsdText(phUsdConstant(shader, "vaddressmode", _time)));
    }
    if (kind.starts_with("gltf_")) {
      // As a place2d of its own, everything the other way about.
      const VtValue about = phUsdConstant(shader, "pivot", _time);
      const GfVec4f p =
          phUsdNumbers(about).value_or(GfVec4f(0.0f, 1.0f, 0.0f, 0.0f));
      const Eigen::Vector2f pivot(p[0], p[1]);
      const Eigen::Vector2f moved =
          constant("offset", 0.0f).cwiseProduct(Eigen::Vector2f(1.0f, -1.0f));
      const float angle =
          constant("rotate", 0.0f).x() * std::numbers::pi_v<float> / 180.0f;
      const Eigen::Vector2f size = constant("scale", 1.0f);
      const float order = id.starts_with("ND_gltf_image_color4") ? 1.0f : 0.0f;
      step.translate(pivot);
      if (kind == "gltf_colorimage" ||
          constant("operationorder", order).x() == 0.0f)
        step.translate(moved).rotate(angle).scale(size);
      else
        step.scale(size).rotate(angle).translate(moved);
      step.translate(-pivot);
    }
    texture.uv.transform = step;
    if (!phUsdUv(shader, "texcoord", _time, texture.uv))
      lose("a layout of " + kind);
    if (id.starts_with("ND_image_float") ||
        id.starts_with("ND_tiledimage_float") ||
        id.starts_with("ND_gltf_image_float"))
      texture.take(0);
    if (output == "outa")
      texture.take(3);
  }

  PhUsdInput input;
  texture.path = _fileOf(shader);
  if (texture.path.empty())
    input.value = texture.fallback;
  else
    input.texture = std::move(texture);
  if (kind == "gltf_image") {
    input = times(std::move(input),
                  this->input(shader, "factor", GfVec4f(1.0f), depth + 1));
  } else if (kind == "gltf_colorimage") {
    for (const char *by : {"color", "geomcolor"}) {
      PhUsdInput factor = this->input(shader, by, GfVec4f(1.0f), depth + 1);
      if (output == "outa" && factor.value)
        factor = valued(GfVec4f((*factor.value)[3]));
      else if (output == "outa" && !factor.isValue())
        continue;
      input = times(std::move(input), std::move(factor));
    }
  } else if (kind == "gltf_normalmap" && input.texture) {
    for (int i = 0; i < 3; ++i) {
      input.texture->scale[i] = 2.0f;
      input.texture->bias[i] = -1.0f;
    }
  }
  return input;
}

PhUsdInput PhUsdMaterialX::times(PhUsdInput a, PhUsdInput b) {
  if (a.isValue())
    std::swap(a, b);
  if (a.isValue()) {
    if (a.value && b.value)
      a.value = times4(*a.value, *b.value);
    return a;
  }
  if (b.isValue()) {
    const GfVec4f by = b.value.value_or(GfVec4f(1.0f));
    if (by[0] == 0.0f && by[1] == 0.0f && by[2] == 0.0f)
      return valued(GfVec4f(0.0f));
    if (a.texture) {
      a.texture->scale = times4(a.texture->scale, by);
      a.texture->bias = times4(a.texture->bias, by);
    } else {
      a.tint = times4(a.tint, by);
    }
    return a;
  }
  // The vertices' colour times the texture's, which a material does.
  if (a.texture && !b.texture && a.primvar.IsEmpty())
    std::swap(a, b);
  if (!a.texture && b.texture && b.primvar.IsEmpty()) {
    b.primvar = a.primvar;
    b.texture->scale = times4(b.texture->scale, a.tint);
    b.texture->bias = times4(b.texture->bias, a.tint);
    return b;
  }
  lose("a texture times another");
  return a;
}

PhUsdInput PhUsdMaterialX::plus(PhUsdInput a, PhUsdInput b) {
  if (a.isValue())
    std::swap(a, b);
  if (a.isValue()) {
    if (a.value && b.value)
      *a.value += *b.value;
    return a;
  }
  if (!b.isValue()) {
    lose("a texture plus another");
    return a;
  }
  const GfVec4f by = b.value.value_or(GfVec4f(0.0f));
  if (a.texture && a.primvar.IsEmpty())
    a.texture->bias += by;
  else if (by[0] != 0.0f || by[1] != 0.0f || by[2] != 0.0f)
    lose("something added to a primvar");
  return a;
}

PhUsdInput PhUsdMaterialX::combined(const std::vector<PhUsdInput> &parts) {
  PhUsdInput whole;
  for (const PhUsdInput &part : parts)
    if (part.texture) {
      if (whole.texture && whole.texture->path != part.texture->path)
        lose("channels out of several textures");
      else if (!whole.texture)
        whole.texture = part.texture;
    } else if (!part.isValue()) {
      lose("channels out of primvars");
    }
  GfVec4f value(0.0f, 0.0f, 0.0f, 1.0f);
  for (size_t i = 0; i < parts.size(); ++i) {
    const auto &texture = parts[i].texture;
    value[i] = parts[i].number(0.0f);
    if (!whole.texture)
      continue;
    const bool same = texture && texture->path == whole.texture->path;
    whole.texture->from[i] = same ? texture->from[0] : 0;
    whole.texture->scale[i] = same ? texture->scale[0] : 0.0f;
    whole.texture->bias[i] = same ? texture->bias[0] : value[i];
  }
  // One channel alone is a number, in every place.
  if (parts.size() == 1) {
    if (whole.texture)
      whole.texture->take(0);
    value = GfVec4f(value[0]);
  }
  if (!whole.texture)
    whole.value = value;
  return whole;
}
