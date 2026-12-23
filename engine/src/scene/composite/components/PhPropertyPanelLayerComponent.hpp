#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhControlLayerComponent.hpp"

#include <memory>
#include <string>
#include <vector>

/// The properties of an object, a row each, with what fits it: a switch, a
/// slider, a choice, a text. The object is any in this scene or another that is
/// open; what is moved here is set there at once, and what moves there is seen
/// here. A row that something else decides -- an expression, a layout, a lock
/// -- is only read.
class PH_API PhPropertyPanelLayerComponent : public PhControlLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPropertyPanelLayerComponent();
  ~PhPropertyPanelLayerComponent() override;

  // The id of the object: a node, or a component on one.
  const std::string &target() const;
  void setTarget(const std::string &id);
  // The names of those to show, in this order; empty for all that there is
  // something for.
  const std::vector<std::string> &properties() const;
  void setProperties(const std::vector<std::string> &names);
  // What the object is called, or the label, on top.
  bool header() const;
  void setHeader(bool header);
  // In pixels; 0 goes by the letters.
  float rowHeight() const;
  void setRowHeight(float pixels);

  // The properties that have a row now, from the top.
  std::vector<std::string> rows() const;
  // Where one is on the layer, in its pixels from the top-left: what its value
  // is worked with. Empty when there is no such row.
  PhRectf rowRect(const std::string &property) const;
  bool isTyping() const;

  bool takesText() const override;
  void beginTyping(std::shared_ptr<PhTextSession> session) override;
  void onTextInput(const PhTextInput &input) override;
  void endTyping(const std::shared_ptr<PhTextSession> &session) override;
  std::vector<TextPlace> textPlaces() const override;
  void typedAt(const std::string &place, const std::string &text) override;

  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {360.0f, 360.0f}; }
  void onUpdateContent() override;

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;

private:
  // The line that is typed is closed, and its text kept or not.
  void finish(bool keep);
};
