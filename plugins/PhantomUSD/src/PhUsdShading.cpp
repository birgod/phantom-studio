#include "PhUsdShading.hpp"

#include <numbers>
#include <string_view>

#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/usd/usdShade/utils.h>

using namespace pxr;

void PhUsdTexture::take(int channel) {
  from.fill(from[channel]);
  scale = GfVec4f(scale[channel]);
  bias = GfVec4f(bias[channel]);
}

std::optional<GfVec4f> phUsdNumbers(const VtValue &value) {
  if (value.IsHolding<bool>())
    return GfVec4f(value.UncheckedGet<bool>() ? 1.0f : 0.0f);
  if (value.CanCast<float>())
    return GfVec4f(VtValue(value).Cast<float>().Get<float>());
  if (value.CanCast<GfVec4f>())
    return VtValue(value).Cast<GfVec4f>().Get<GfVec4f>();
  if (value.CanCast<GfVec3f>()) {
    const GfVec3f v = VtValue(value).Cast<GfVec3f>().Get<GfVec3f>();
    return GfVec4f(v[0], v[1], v[2], 1.0f);
  }
  if (value.CanCast<GfVec2f>()) {
    const GfVec2f v = VtValue(value).Cast<GfVec2f>().Get<GfVec2f>();
    return GfVec4f(v[0], v[1], 0.0f, 1.0f);
  }
  return std::nullopt;
}

std::string phUsdText(const VtValue &value) {
  if (value.IsHolding<TfToken>())
    return value.UncheckedGet<TfToken>().GetString();
  if (value.IsHolding<std::string>())
    return value.UncheckedGet<std::string>();
  return {};
}

UsdAttribute phUsdSource(const UsdShadeShader &shader, const char *name) {
  const UsdShadeInput input = shader.GetInput(TfToken(name));
  if (!input)
    return {};
  const auto sources = input.GetValueProducingAttributes();
  return sources.empty() ? UsdAttribute() : sources[0];
}

VtValue phUsdConstant(const UsdShadeShader &shader, const char *name,
                      UsdTimeCode time) {
  VtValue value;
  if (const UsdAttribute source = phUsdSource(shader, name);
      source &&
      UsdShadeUtils::GetType(source.GetName()) == UsdShadeAttributeType::Input)
    source.Get(&value, time);
  return value;
}

UsdShadeShader phUsdFeeding(const UsdShadeShader &shader, const char *name,
                            TfToken *id) {
  const UsdAttribute source = phUsdSource(shader, name);
  if (!source ||
      UsdShadeUtils::GetType(source.GetName()) != UsdShadeAttributeType::Output)
    return UsdShadeShader();
  const UsdShadeShader feeding(source.GetPrim());
  if (feeding)
    feeding.GetShaderId(id);
  return feeding;
}

PhTextureWrap phUsdWrap(const std::string &name) {
  if (name == "clamp" || name == "black" || name == "constant")
    return PhTextureWrap::ClampToEdge;
  if (name == "mirror")
    return PhTextureWrap::MirroredRepeat;
  return PhTextureWrap::Repeat;
}

PhUsdTexture phUsdUvTexture(const UsdShadeShader &shader,
                            const std::string &output, UsdTimeCode time) {
  PhUsdTexture texture;
  texture.scale = phUsdNumbers(phUsdConstant(shader, "scale", time))
                      .value_or(GfVec4f(1.0f));
  texture.bias =
      phUsdNumbers(phUsdConstant(shader, "bias", time)).value_or(GfVec4f(0.0f));
  texture.fallback = phUsdNumbers(phUsdConstant(shader, "fallback", time));
  if (const std::string space =
          phUsdText(phUsdConstant(shader, "sourceColorSpace", time));
      !space.empty())
    texture.colorSpace = space;
  if (output.size() == 1)
    if (const size_t at = std::string_view("rgba").find(output[0]);
        at != std::string_view::npos)
      texture.take(static_cast<int>(at));
  texture.wrapU = phUsdWrap(phUsdText(phUsdConstant(shader, "wrapS", time)));
  texture.wrapV = phUsdWrap(phUsdText(phUsdConstant(shader, "wrapT", time)));
  phUsdUv(shader, "st", time, texture.uvSet, texture.uv);
  return texture;
}

bool phUsdUv(UsdShadeShader shader, const char *input, UsdTimeCode time,
             TfToken &set, Eigen::Affine2f &transform) {
  constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;
  // Longer chains than this are loops.
  for (int depth = 0; depth < 16; ++depth) {
    TfToken id;
    shader = phUsdFeeding(shader, input, &id);
    if (!shader)
      return true;
    std::string_view kind = id.GetString();
    const auto is = [&](std::string_view name) {
      return kind.starts_with(name);
    };
    const auto numbers = [&](const char *name, float fallback) {
      const GfVec4f v = phUsdNumbers(phUsdConstant(shader, name, time))
                            .value_or(GfVec4f(fallback));
      return Eigen::Vector2f(v[0], v[1]);
    };
    // What it does to the coordinates; `transform` is of what comes after.
    Eigen::Affine2f step = Eigen::Affine2f::Identity();
    input = "in";
    if (kind.starts_with("ND_"))
      kind.remove_prefix(3);
    if (is("UsdTransform2d")) {
      step.translate(numbers("translation", 0.0f));
      step.rotate(numbers("rotation", 0.0f).x() * kDegree);
      step.scale(numbers("scale", 1.0f));
    } else if (is("place2d")) {
      const Eigen::Vector2f pivot = numbers("pivot", 0.0f);
      const Eigen::Vector2f size = numbers("scale", 1.0f).cwiseInverse();
      const Eigen::Vector2f offset = numbers("offset", 0.0f);
      const float angle = -numbers("rotate", 0.0f).x() * kDegree;
      step.translate(pivot);
      if (numbers("operationorder", 0.0f).x() == 0.0f)
        step.translate(-offset).rotate(angle).scale(size);
      else
        step.scale(size).rotate(angle).translate(-offset);
      step.translate(-pivot);
      input = "texcoord";
    } else if (is("rotate2d")) {
      step.rotate(-numbers("amount", 0.0f).x() * kDegree);
    } else if (is("multiply_vector2")) {
      step.scale(numbers("in2", 1.0f));
      input = "in1";
    } else if (is("divide_vector2")) {
      step.scale(numbers("in2", 1.0f).cwiseInverse());
      input = "in1";
    } else if (is("add_vector2")) {
      step.translate(numbers("in2", 0.0f));
      input = "in1";
    } else if (is("subtract_vector2")) {
      step.translate(-numbers("in2", 0.0f));
      input = "in1";
    } else if (is("texcoord")) {
      const int index = static_cast<int>(numbers("index", 0.0f).x());
      set = TfToken(index == 0 ? "st" : "st" + std::to_string(index));
      return true;
    } else if (is("geompropvalue") || is("UsdPrimvarReader")) {
      if (const std::string name = phUsdText(phUsdConstant(
              shader, is("geompropvalue") ? "geomprop" : "varname", time));
          !name.empty())
        set = TfToken(name);
      return true;
    } else if (!is("dot")) {
      return false;
    }
    transform = transform * step;
  }
  return false;
}
