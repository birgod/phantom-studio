#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhControlLayerComponent.hpp"

#include <memory>
#include <string>
#include <vector>

class PhTableResource;

/// Rows to choose one of, as many as there are: those of a Table, or a list of
/// words. A press chooses, a drag or the wheel scrolls. `value` is which, from
/// 0, and -1 is none.
class PH_API PhListLayerComponent : public PhControlLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhListLayerComponent();
  ~PhListLayerComponent() override;

  // Kept as it is set, also when there is no such row: the table may be filled
  // after it.
  int value() const;
  void setValue(int value);
  // What the chosen row says in its first column; empty with none.
  std::string selected() const;
  int rowCount() const;

  // When there is no table.
  const std::vector<std::string> &items() const;
  void setItems(const std::vector<std::string> &items);
  PhRef<PhTableResource> table() const;
  void setTable(PhRef<PhTableResource> table);
  // Those of the table that are shown, in this order; empty for all.
  const std::vector<std::string> &columns() const;
  void setColumns(const std::vector<std::string> &columns);
  // The names of the columns, over the rows of a table.
  bool header() const;
  void setHeader(bool header);
  // In pixels; 0 goes by the letters.
  float rowHeight() const;
  void setRowHeight(float pixels);

  // How far down it is, in pixels.
  float scrolled() const;

  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {300.0f, 300.0f}; }
  void onUpdateContent() override;

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  PhVariant told() const override { return PhVariant(value()); }
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;

private:
  void renewed();
};
