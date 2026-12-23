#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhControlLayerComponent.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

/// Something to press: `value` is true for as long as it is held. A graph hears
/// of each press with a Control node.
class PH_API PhButtonLayerComponent : public PhControlLayerComponent {
private:
  bool _value = false;
  int _held = 0;

public:
  bool value() const { return _value; }

  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {140.0f, 60.0f}; }

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  PhVariant told() const override { return PhVariant(value()); }
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;

private:
  void setHeld(int held);
};

/// A switch, which a press turns over.
class PH_API PhToggleLayerComponent : public PhControlLayerComponent {
private:
  bool _value = false;

public:
  bool value() const { return _value; }
  void setValue(bool value);

  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {140.0f, 60.0f}; }

protected:
  void pointed(const PhLayerPointer &pointer) override;
  PhVariant told() const override { return PhVariant(value()); }
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;
};

/// One of a few, all of them in view: beside each other on a layer wider than
/// high, under each other on another. `value` is which, from 0.
class PH_API PhSelectorLayerComponent : public PhControlLayerComponent {
private:
  std::vector<std::string> _items{"A", "B", "C"};
  int _value = 0;

public:
  const std::vector<std::string> &items() const { return _items; }
  void setItems(const std::vector<std::string> &items);
  int value() const;
  void setValue(int value);
  // The words of it.
  std::string selected() const;

  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {300.0f, 50.0f}; }

protected:
  void pointed(const PhLayerPointer &pointer) override;
  PhVariant told() const override { return PhVariant(value()); }
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;
};

/// A text, typed at an output window that shows it once it is pressed, or in a
/// browser. It is the new value with Enter, or as something else is pressed;
/// Escape leaves the one there was.
class PH_API PhTextFieldLayerComponent : public PhControlLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
  std::string _value;

public:
  PhTextFieldLayerComponent();
  ~PhTextFieldLayerComponent() override;

  const std::string &value() const { return _value; }
  void setValue(const std::string &value);

  bool takesText() const override { return true; }
  std::string text() const override { return _value; }
  void typed(const std::string &text) override { setValue(text); }
  void beginTyping(std::shared_ptr<PhTextSession> session) override;
  void onTextInput(const PhTextInput &input) override;
  void endTyping(const std::shared_ptr<PhTextSession> &session) override;
  // Whether it has the keyboard of an output window.
  bool isTyping() const;

  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {300.0f, 50.0f}; }

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  PhVariant told() const override { return PhVariant(value()); }
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;

private:
  // The keyboard is given back, with what was typed kept or not.
  void finish(bool keep);
};

/// The keys of a piano. What is played goes to a sound graph through a Keyboard
/// Notes node, without waiting for a frame of the picture; `value` is the last
/// key, 60 being middle C. The lower on a key it is pressed, the harder.
class PH_API PhKeyboardLayerComponent : public PhControlLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhKeyboardLayerComponent();
  ~PhKeyboardLayerComponent() override;

  int lowest() const;
  void setLowest(int note);
  int octaves() const;
  void setOctaves(int octaves);
  int channel() const;
  void setChannel(int channel);
  int value() const;

  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {560.0f, 160.0f}; }

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  PhVariant told() const override { return PhVariant(value()); }
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;
};
