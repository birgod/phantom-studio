#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhControlLayerComponent.hpp"

#include <memory>
#include <string>
#include <vector>

/// Several stretches of one line, that never lie over each other: the zones of
/// a keyboard, the parts of a clip to loop. A drag where there is none makes
/// one, one of its ends or all of it is moved as a range slider's, no further
/// than the next, and a double click takes it away.
class PH_API PhRangesLayerComponent : public PhControlLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  static constexpr int kMost = 128;

  PhRangesLayerComponent();
  ~PhRangesLayerComponent() override;

  // From where to where each is, two numbers for each and the lowest first. Of
  // those it is given, ones that lie over each other become one.
  std::vector<double> ranges() const;
  void setRanges(const std::vector<double> &ranges);
  // How many there may be.
  int most() const;
  void setMost(int count);
  double minimum() const;
  void setMinimum(double minimum);
  double maximum() const;
  void setMaximum(double maximum);
  double step() const;
  void setStep(double step);

  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {400.0f, 48.0f}; }

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;

private:
  void changed(const std::vector<double> &before);
};

/// Points with a circle each, and a hand among them: how near it is to every
/// one, 1 at its point and 0 at the edge of its circle. To go between several
/// looks or sounds at once.
class PH_API PhBlendPadLayerComponent : public PhControlLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  static constexpr int kMost = 64;

  PhBlendPadLayerComponent();
  ~PhBlendPadLayerComponent() override;

  // Where the hand is, 0 to 1 across the pad and up.
  const PhVector2f &value() const;
  void setValue(const PhVector2f &value);
  // A line for each: "Warm = 0.2, 0.8, 0.5" is its name, how far across and up
  // it is, and how large its circle is.
  const std::vector<std::string> &points() const;
  void setPoints(const std::vector<std::string> &lines);
  // Together they are 1, wherever at least one of them is reached.
  bool shared() const;
  void setShared(bool shared);
  // A point that is dragged moves; otherwise the hand goes there.
  bool movable() const;
  void setMovable(bool movable);
  // How near it is to each, in their order.
  std::vector<double> weights() const;

  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {260.0f, 260.0f}; }

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;

private:
  void tellWeights();
};

/// Rows and columns of cells: which input goes to which output, which step
/// plays which sound. A press switches one, and a stroke all it goes over the
/// same way.
class PH_API PhMatrixLayerComponent : public PhControlLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  static constexpr int kMost = 64; // rows, and columns

  PhMatrixLayerComponent();
  ~PhMatrixLayerComponent() override;

  int columns() const;
  void setColumns(int columns);
  int rows() const;
  void setRows(int rows);
  // Row by row from the top, 0 is off and 1 on.
  std::vector<double> cells() const;
  void setCells(const std::vector<double> &cells);
  // How much, and not only whether: a drag up or down changes one cell.
  bool levels() const;
  void setLevels(bool levels);
  // One that is switched on switches off the others of its row, or of its
  // column. Of both, each input goes to one output of its own.
  bool onePerRow() const;
  void setOnePerRow(bool one);
  bool onePerColumn() const;
  void setOnePerColumn(bool one);
  const std::vector<std::string> &rowNames() const;
  void setRowNames(const std::vector<std::string> &names);
  const std::vector<std::string> &columnNames() const;
  void setColumnNames(const std::vector<std::string> &names);

  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {320.0f, 240.0f}; }

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;

private:
  void put(int column, int row, double level);
};
