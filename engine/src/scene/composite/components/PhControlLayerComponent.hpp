#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "math/PhRect.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <memory>
#include <string>
#include <vector>

class PhControlState;
class PhFontResource;
class PhPanelPainter;
class PhTextSession;
struct PhTextInput;

/**
 * @brief A control on a panel: what a hand moves, or an eye reads, in a show
 *
 * It is on a layer like any picture: laid out in the same way, drawn by the
 * same canvas, over whatever is under it. While the scene plays it is touched
 * where the canvas is shown -- in an output window, in the editor's view that
 * takes the input, and in a browser (PhCanvasPageNode).
 *
 * Its value is a property like any other. What it moves is linked to it
 * ("<-> @Fader.value"), or worked out from it in an expression; a graph hears
 * of it with a Control node.
 *
 * How it looks is a list of shapes (PhPanelPainter), made again only when
 * something about it changed.
 */
class PH_API PhControlLayerComponent : public PhLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  ~PhControlLayerComponent() override;

  const std::string &label() const;
  void setLabel(const std::string &label);
  // One the machine has when there is none.
  PhRef<PhFontResource> font() const;
  void setFont(PhRef<PhFontResource> font);
  // How high its letters are, in pixels; 0 goes by the size of the layer.
  float textSize() const;
  void setTextSize(float pixels);
  // Of what is on, filled, or at the value.
  PhColor color() const;
  void setColor(const PhColor &color);
  PhColor background() const;
  void setBackground(const PhColor &color);
  PhColor textColor() const;
  void setTextColor(const PhColor &color);

  // What it looks like now, and a number that is another whenever that is.
  const PhPanelPainter &look() const;
  uint64_t lookRevision() const;
  const std::shared_ptr<PhControlState> &state() const;

  // Whether what is typed goes into it, and that: a browser has a keyboard of
  // its own for it, and hands over the whole.
  virtual bool takesText() const { return false; }
  virtual std::string text() const { return {}; }
  virtual void typed(const std::string & /*text*/) {}
  // The same for one with several places to type in among other things: a row
  // each of a property panel. What is typed goes to the place of that name.
  struct TextPlace {
    std::string name;
    // In the layer's pixels, from its top-left; empty while it is out of sight.
    PhRectf rect;
    std::string text;
    bool operator==(const TextPlace &other) const = default;
  };
  virtual std::vector<TextPlace> textPlaces() const { return {}; }
  virtual void typedAt(const std::string & /*place*/,
                       const std::string & /*text*/) {}
  // At an output window it is typed into the control itself, from the press
  // that gives it the keyboard to where either has had enough (PhTextSession).
  virtual void beginTyping(std::shared_ptr<PhTextSession> /*session*/) {}
  virtual void onTextInput(const PhTextInput & /*input*/) {}
  // What was typed is kept.
  virtual void endTyping(const std::shared_ptr<PhTextSession> & /*session*/) {}

  void onPointer(const PhLayerPointer &pointer) override;
  void onUpdateContent() override;
  void render2d(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho,
                PhGpuTextureFormat colorFormat) override;

protected:
  PhControlLayerComponent();

  void onStop() override;

  // It does not look as it did.
  void touch();
  // The value is another: whoever listens is told, and it is drawn again.
  void tell(const char *property, const PhVariant &value);

  // What it is at now, as tell() has it: a graph is given that from the
  // beginning, before anything moved it. Nothing for one that tells nothing.
  virtual PhVariant told() const { return {}; }

  virtual void paint(PhPanelPainter &painter, const PhVector2f &size) const = 0;
  // While the scene plays. A press is heard by nobody else until its release.
  virtual void pointed(const PhLayerPointer & /*pointer*/) {}
  // Whether the pointer that came last with a press was there a moment before:
  // the second of a double click.
  bool isSecondPress() const;

  float letters(const PhVector2f &size) const;
  static PhColor mix(const PhColor &from, const PhColor &to, float amount);
  static std::string numberText(double value, double minimum, double maximum,
                                double step);
};

/// What controls of one number share.
class PH_API PhNumberControlLayerComponent : public PhControlLayerComponent {
private:
  double _value = 0.0;
  double _minimum = 0.0;
  double _maximum = 1.0;
  double _step = 0.0;
  double _initial = 0.0;
  double _begun = 0.0; // where a drag began, as part of the way
  PhVector2f _from{0.0f, 0.0f};
  int _pointer = -1;

public:
  // Between the two ends, and on a step when there are steps. What it is set
  // to is kept as it is: an end may be loaded after it.
  double value() const;
  void setValue(double value);
  double minimum() const { return _minimum; }
  void setMinimum(double minimum);
  double maximum() const { return _maximum; }
  void setMaximum(double maximum);
  // 0 for none.
  double step() const { return _step; }
  void setStep(double step);
  // Where a double click takes it back to.
  double initial() const { return _initial; }
  void setInitial(double initial);

  bool takesPointer() const override { return true; }

protected:
  // How far along it is, 0 to 1.
  float part() const;
  void setPart(double part);
  std::string valueText() const;
  PhVariant told() const override { return PhVariant(value()); }

  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  // How far along a point is, for one that goes to where it is pressed; less
  // than 0 for one that is turned, which moves with the drag from anywhere.
  virtual double partAt(const PhLayerPointer &pointer) const = 0;

private:
  void changed(double before);
};
