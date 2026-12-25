#pragma once

#include <core/PhColor.hpp>
#include <graph/PhShaderGraphCompiler.hpp>
#include <math/PhVector.hpp>
#include "PhShaderNode.hpp"

// The surface a material shows.
class PhShaderSurfaceNode : public PhShaderOutputNode {
public:
  using Shading = PhShaderGraphProgram::Shading;

  PhShaderSurfaceNode();
  void write(PhShaderWriter &out) const override;
  const char *offsetInput(const PhShaderWriter &out) const override;
  const char *cutoutInput(const PhShaderWriter &out) const override;
  const char *lightInput() const override {
    return _shading == Shading::Custom ? "lighting" : nullptr;
  }

  Shading shading() const override { return _shading; }
  void setShading(Shading shading) { change(_shading, shading, "shading"); }

  const PhColor &baseColor() const { return _baseColor; }
  void setBaseColor(const PhColor &v) { change(_baseColor, v, "baseColor"); }
  float opacity() const { return _opacity; }
  void setOpacity(float v) { change(_opacity, v, "opacity"); }
  float metalness() const { return _metalness; }
  void setMetalness(float v) { change(_metalness, v, "metalness"); }
  float roughness() const { return _roughness; }
  void setRoughness(float v) { change(_roughness, v, "roughness"); }
  float occlusion() const { return _occlusion; }
  void setOcclusion(float v) { change(_occlusion, v, "occlusion"); }
  const PhColor &emission() const { return _emission; }
  void setEmission(const PhColor &v) { change(_emission, v, "emission"); }
  float emissionLuminance() const { return _emissionLuminance; }
  void setEmissionLuminance(float v) {
    change(_emissionLuminance, v, "emissionLuminance");
  }
  float specularWeight() const { return _specularWeight; }
  void setSpecularWeight(float v) {
    change(_specularWeight, v, "specularWeight");
  }
  float specularIor() const { return _specularIor; }
  void setSpecularIor(float v) { change(_specularIor, v, "specularIor"); }
  const PhColor &specularColor() const { return _specularColor; }
  void setSpecularColor(const PhColor &v) {
    change(_specularColor, v, "specularColor");
  }
  float diffuseRoughness() const { return _diffuseRoughness; }
  void setDiffuseRoughness(float v) {
    change(_diffuseRoughness, v, "diffuseRoughness");
  }
  float coatWeight() const { return _coatWeight; }
  void setCoatWeight(float v) { change(_coatWeight, v, "coatWeight"); }
  float coatRoughness() const { return _coatRoughness; }
  void setCoatRoughness(float v) { change(_coatRoughness, v, "coatRoughness"); }
  float coatIor() const { return _coatIor; }
  void setCoatIor(float v) { change(_coatIor, v, "coatIor"); }
  float anisotropy() const { return _anisotropy; }
  void setAnisotropy(float v) { change(_anisotropy, v, "anisotropy"); }
  float fuzzWeight() const { return _fuzzWeight; }
  void setFuzzWeight(float v) { change(_fuzzWeight, v, "fuzzWeight"); }
  const PhColor &fuzzColor() const { return _fuzzColor; }
  void setFuzzColor(const PhColor &v) { change(_fuzzColor, v, "fuzzColor"); }
  float fuzzRoughness() const { return _fuzzRoughness; }
  void setFuzzRoughness(float v) { change(_fuzzRoughness, v, "fuzzRoughness"); }
  const PhVector3f &offset() const { return _offset; }
  void setOffset(const PhVector3f &v) { change(_offset, v, "offset"); }
  float maxOffset() const override { return _maxOffset; }
  void setMaxOffset(float v) { change(_maxOffset, v, "maxOffset"); }

private:
  Shading _shading = Shading::Pbr;
  PhColor _baseColor = PhColor(0.8f, 0.8f, 0.8f, 1.0f);
  float _opacity = 1.0f;
  float _metalness = 0.0f;
  float _roughness = 0.5f;
  float _occlusion = 1.0f;
  PhColor _emission = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  float _emissionLuminance = 1.0f;
  float _specularWeight = 1.0f;
  float _specularIor = 1.5f;
  PhColor _specularColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float _diffuseRoughness = 0.0f;
  float _coatWeight = 0.0f;
  float _coatRoughness = 0.0f;
  float _coatIor = 1.6f;
  float _anisotropy = 0.0f;
  float _fuzzWeight = 0.0f;
  PhColor _fuzzColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float _fuzzRoughness = 0.5f;
  PhVector3f _offset = PhVector3f::Zero();
  float _maxOffset = 1.0f;
};
