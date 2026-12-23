#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhControlLayerComponent.hpp"

#include <string>
#include <vector>

/// One of many, of which only the chosen is in view: a press opens the list of
/// them, over whatever else is on the canvas, and a press beside it closes it
/// again. `value` is which, from 0.
///
/// The list goes where there is room for it on the canvas, down or up, and is
/// dragged or wheeled along when there is not enough. Pressed, drawn along it
/// and let go, all in one go, chooses as well.
class PH_API PhMenuLayerComponent : public PhControlLayerComponent {
private:
  std::vector<std::string> _items{"A", "B", "C"};
  int _value = 0;

  bool _isOpen = false;
  int _first = 0;  // of those in view
  int _under = -1; // the one a finger is on
  int _pointer = -1;
  bool _opened = false; // by the press that is still held
  bool _dragged = false;
  float _from = 0.0f; // where the drag began, and with which first
  int _fromFirst = 0;

public:
  const std::vector<std::string> &items() const { return _items; }
  void setItems(const std::vector<std::string> &items);
  int value() const;
  void setValue(int value);
  // The words of it.
  std::string selected() const;

  bool isOpen() const override { return _isOpen; }
  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {240.0f, 48.0f}; }

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  PhVariant told() const override { return PhVariant(value()); }
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;

private:
  // Where the list is, in the layer's pixels.
  struct List {
    float top = 0.0f;
    float row = 1.0f; // how high one is
    int shown = 0;    // how many are in view
  };
  List listOf(const PhVector2f &size) const;
  int itemAt(const PhLayerPointer &pointer) const;
  void setFirst(int first, const PhVector2f &size);
  void open(const PhVector2f &size);
  void close();
};
