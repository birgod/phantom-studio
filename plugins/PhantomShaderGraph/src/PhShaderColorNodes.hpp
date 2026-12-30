#pragma once

#include <core/PhColor.hpp>
#include <math/PhVector.hpp>
#include "PhShaderNode.hpp"

// A colour by its hue, saturation and value: changed by them, and read.
class PhShaderHsvNode : public PhShaderNode {
public:
  PhShaderHsvNode();
  void write(PhShaderWriter &out) const override;
  const PhColor &color() const { return _color; }
  void setColor(const PhColor &v) { change(_color, v, "color"); }
  float hue() const { return _hue; }
  void setHue(float v) { change(_hue, v, "hue"); }
  float saturation() const { return _saturation; }
  void setSaturation(float v) { change(_saturation, v, "saturation"); }
  float value() const { return _value; }
  void setValue(float v) { change(_value, v, "value"); }

private:
  PhColor _color = PhColor(1.0f, 0.0f, 0.0f, 1.0f);
  float _hue = 0.0f;
  float _saturation = 1.0f;
  float _value = 1.0f;
};

// Its numbers further from a middle one, or nearer to it.
class PhShaderContrastNode : public PhShaderNode {
public:
  PhShaderContrastNode();
  void write(PhShaderWriter &out) const override;
  const PhColor &color() const { return _color; }
  void setColor(const PhColor &v) { change(_color, v, "color"); }
  float contrast() const { return _contrast; }
  void setContrast(float v) { change(_contrast, v, "contrast"); }
  float pivot() const { return _pivot; }
  void setPivot(float v) { change(_pivot, v, "pivot"); }

private:
  PhColor _color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float _contrast = 1.0f;
  float _pivot = 0.5f;
};

// Each channel of what comes out made of the three that go in.
class PhShaderChannelMixerNode : public PhShaderNode {
public:
  PhShaderChannelMixerNode();
  void write(PhShaderWriter &out) const override;
  const PhColor &color() const { return _color; }
  void setColor(const PhColor &v) { change(_color, v, "color"); }
  const PhVector3f &red() const { return _red; }
  void setRed(const PhVector3f &v) { change(_red, v, "red"); }
  const PhVector3f &green() const { return _green; }
  void setGreen(const PhVector3f &v) { change(_green, v, "green"); }
  const PhVector3f &blue() const { return _blue; }
  void setBlue(const PhVector3f &v) { change(_blue, v, "blue"); }

private:
  PhColor _color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  PhVector3f _red = PhVector3f(1.0f, 0.0f, 0.0f);
  PhVector3f _green = PhVector3f(0.0f, 1.0f, 0.0f);
  PhVector3f _blue = PhVector3f(0.0f, 0.0f, 1.0f);
};

// Each channel along a line of its own, through five points.
class PhShaderColorCurvesNode : public PhShaderNode {
public:
  PhShaderColorCurvesNode();
  void write(PhShaderWriter &out) const override;
  const PhColor &color() const { return _color; }
  void setColor(const PhColor &v) { change(_color, v, "color"); }
  const PhColor &blacks() const { return _blacks; }
  void setBlacks(const PhColor &v) { change(_blacks, v, "blacks"); }
  const PhColor &shadows() const { return _shadows; }
  void setShadows(const PhColor &v) { change(_shadows, v, "shadows"); }
  const PhColor &midtones() const { return _midtones; }
  void setMidtones(const PhColor &v) { change(_midtones, v, "midtones"); }
  const PhColor &lights() const { return _lights; }
  void setLights(const PhColor &v) { change(_lights, v, "lights"); }
  const PhColor &whites() const { return _whites; }
  void setWhites(const PhColor &v) { change(_whites, v, "whites"); }

private:
  PhColor _color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  PhColor _blacks = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  PhColor _shadows = PhColor(0.25f, 0.25f, 0.25f, 1.0f);
  PhColor _midtones = PhColor(0.5f, 0.5f, 0.5f, 1.0f);
  PhColor _lights = PhColor(0.75f, 0.75f, 0.75f, 1.0f);
  PhColor _whites = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
};

// Looked up in a table each of the graph's users gives.
class PhShaderLutNode : public PhShaderNode {
public:
  PhShaderLutNode();
  void write(PhShaderWriter &out) const override;
  const std::string &lut() const { return _lut; }
  void setLut(const std::string &v) { change(_lut, v, "lut"); }
  const std::string &description() const { return _description; }
  void setDescription(const std::string &v) {
    change(_description, v, "description");
  }
  const PhColor &color() const { return _color; }
  void setColor(const PhColor &v) { change(_color, v, "color"); }
  float amount() const { return _amount; }
  void setAmount(float v) { change(_amount, v, "amount"); }

private:
  std::string _lut = "lut";
  std::string _description;
  PhColor _color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float _amount = 1.0f;
};

// As taken in another light.
class PhShaderWhiteBalanceNode : public PhShaderNode {
public:
  PhShaderWhiteBalanceNode();
  void write(PhShaderWriter &out) const override;
  const PhColor &color() const { return _color; }
  void setColor(const PhColor &v) { change(_color, v, "color"); }
  float temperature() const { return _temperature; }
  void setTemperature(float v) { change(_temperature, v, "temperature"); }
  float tint() const { return _tint; }
  void setTint(float v) { change(_tint, v, "tint"); }

private:
  PhColor _color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float _temperature = 6500.0f;
  float _tint = 0.0f;
};

// The colour of what glows.
class PhShaderColorTemperatureNode : public PhShaderNode {
public:
  PhShaderColorTemperatureNode();
  void write(PhShaderWriter &out) const override;
  float temperature() const { return _temperature; }
  void setTemperature(float v) { change(_temperature, v, "temperature"); }

private:
  float _temperature = 6500.0f;
};
