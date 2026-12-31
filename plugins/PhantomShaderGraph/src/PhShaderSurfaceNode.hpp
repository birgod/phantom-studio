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
  float coatDarkening() const { return _coatDarkening; }
  void setCoatDarkening(float v) { change(_coatDarkening, v, "coatDarkening"); }
  const PhColor &coatColor() const { return _coatColor; }
  void setCoatColor(const PhColor &v) { change(_coatColor, v, "coatColor"); }
  float coatAnisotropy() const { return _coatAnisotropy; }
  void setCoatAnisotropy(float v) {
    change(_coatAnisotropy, v, "coatAnisotropy");
  }
  float thinFilmWeight() const { return _thinFilmWeight; }
  void setThinFilmWeight(float v) {
    change(_thinFilmWeight, v, "thinFilmWeight");
  }
  float thinFilmThickness() const { return _thinFilmThickness; }
  void setThinFilmThickness(float v) {
    change(_thinFilmThickness, v, "thinFilmThickness");
  }
  float thinFilmIor() const { return _thinFilmIor; }
  void setThinFilmIor(float v) { change(_thinFilmIor, v, "thinFilmIor"); }
  float anisotropy() const { return _anisotropy; }
  void setAnisotropy(float v) { change(_anisotropy, v, "anisotropy"); }
  float retroreflection() const { return _retroreflection; }
  void setRetroreflection(float v) {
    change(_retroreflection, v, "retroreflection");
  }
  float fuzzWeight() const { return _fuzzWeight; }
  void setFuzzWeight(float v) { change(_fuzzWeight, v, "fuzzWeight"); }
  const PhColor &fuzzColor() const { return _fuzzColor; }
  void setFuzzColor(const PhColor &v) { change(_fuzzColor, v, "fuzzColor"); }
  float fuzzRoughness() const { return _fuzzRoughness; }
  void setFuzzRoughness(float v) { change(_fuzzRoughness, v, "fuzzRoughness"); }
  float transmissionWeight() const { return _transmissionWeight; }
  void setTransmissionWeight(float v) {
    change(_transmissionWeight, v, "transmissionWeight");
  }
  const PhColor &transmissionColor() const { return _transmissionColor; }
  void setTransmissionColor(const PhColor &v) {
    change(_transmissionColor, v, "transmissionColor");
  }
  float transmissionDepth() const { return _transmissionDepth; }
  void setTransmissionDepth(float v) {
    change(_transmissionDepth, v, "transmissionDepth");
  }
  float transmissionDispersionScale() const {
    return _transmissionDispersionScale;
  }
  void setTransmissionDispersionScale(float v) {
    change(_transmissionDispersionScale, v, "transmissionDispersionScale");
  }
  float transmissionDispersionAbbeNumber() const {
    return _transmissionDispersionAbbeNumber;
  }
  void setTransmissionDispersionAbbeNumber(float v) {
    change(_transmissionDispersionAbbeNumber, v,
           "transmissionDispersionAbbeNumber");
  }
  float thickness() const { return _thickness; }
  void setThickness(float v) { change(_thickness, v, "thickness"); }
  bool thinWalled() const { return _thinWalled; }
  void setThinWalled(bool v) { change(_thinWalled, v, "thinWalled"); }
  float subsurfaceWeight() const { return _subsurfaceWeight; }
  void setSubsurfaceWeight(float v) {
    change(_subsurfaceWeight, v, "subsurfaceWeight");
  }
  const PhColor &subsurfaceColor() const { return _subsurfaceColor; }
  void setSubsurfaceColor(const PhColor &v) {
    change(_subsurfaceColor, v, "subsurfaceColor");
  }
  float subsurfaceRadius() const { return _subsurfaceRadius; }
  void setSubsurfaceRadius(float v) {
    change(_subsurfaceRadius, v, "subsurfaceRadius");
  }
  const PhColor &subsurfaceRadiusScale() const {
    return _subsurfaceRadiusScale;
  }
  void setSubsurfaceRadiusScale(const PhColor &v) {
    change(_subsurfaceRadiusScale, v, "subsurfaceRadiusScale");
  }
  float subsurfaceScatterAnisotropy() const {
    return _subsurfaceScatterAnisotropy;
  }
  void setSubsurfaceScatterAnisotropy(float v) {
    change(_subsurfaceScatterAnisotropy, v, "subsurfaceScatterAnisotropy");
  }
  float subsurfaceTranslucency() const { return _subsurfaceTranslucency; }
  void setSubsurfaceTranslucency(float v) {
    change(_subsurfaceTranslucency, v, "subsurfaceTranslucency");
  }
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
  float _coatDarkening = 0.0f;
  PhColor _coatColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float _coatAnisotropy = 0.0f;
  float _thinFilmWeight = 0.0f;
  float _thinFilmThickness = 0.5f;
  float _thinFilmIor = 1.4f;
  float _anisotropy = 0.0f;
  float _retroreflection = 0.0f;
  float _fuzzWeight = 0.0f;
  PhColor _fuzzColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float _fuzzRoughness = 0.5f;
  // As the PBR material has them.
  float _transmissionWeight = 0.0f;
  PhColor _transmissionColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float _transmissionDepth = 0.0f;
  float _transmissionDispersionScale = 0.0f;
  float _transmissionDispersionAbbeNumber = 20.0f;
  float _thickness = 0.1f;
  bool _thinWalled = false;
  float _subsurfaceWeight = 0.0f;
  PhColor _subsurfaceColor = PhColor(0.8f, 0.8f, 0.8f, 1.0f);
  float _subsurfaceRadius = 0.01f;
  PhColor _subsurfaceRadiusScale = PhColor(1.0f, 0.5f, 0.25f, 1.0f);
  float _subsurfaceScatterAnisotropy = 0.0f;
  float _subsurfaceTranslucency = 0.0f;
  PhVector3f _offset = PhVector3f::Zero();
  float _maxOffset = 1.0f;
};
