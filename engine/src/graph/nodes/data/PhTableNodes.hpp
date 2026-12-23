#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhTableResource;

// A row of a Table as it is now: by its number, or the first with what comes in
// at `row` in a column.
class PH_API PhTableRowNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTableRowNode();
  ~PhTableRowNode() override;

  PhRef<PhTableResource> table() const;
  void setTable(PhRef<PhTableResource> table);
  // The column rows are looked for in; empty, by their numbers.
  const std::string &by() const;
  void setBy(const std::string &column);
  // The column `value` is of.
  const std::string &column() const;
  void setColumn(const std::string &column);
  std::string columnOptions() const;

  // Whether it has a table to read.
  PhDiagnostic status() const;

  void process() override;

protected:
  void onStart() override;
};

// The cells of a column of a Table as they are now, as a list.
class PH_API PhTableColumnNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTableColumnNode();
  ~PhTableColumnNode() override;

  PhRef<PhTableResource> table() const;
  void setTable(PhRef<PhTableResource> table);
  const std::string &column() const;
  void setColumn(const std::string &column);
  std::string columnOptions() const;

  PhDiagnostic status() const;

  void process() override;

protected:
  void onStart() override;
};

enum class PhTableEdit {
  SetValue, // one cell
  SetRow,   // the cells of a row
  AddRow,   // a new one, at the end
  RemoveRow,
  Clear,
  Reset,     // back at what the table starts with
  SetColumn, // a column, from the first row down
};

// Writes to a Table when triggered.
class PH_API PhWriteTableNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWriteTableNode();
  ~PhWriteTableNode() override;

  PhRef<PhTableResource> table() const;
  void setTable(PhRef<PhTableResource> table);
  PhTableEdit operation() const;
  void setOperation(PhTableEdit operation);
  // The column rows are looked for in; empty, by their numbers. What is set in
  // a row there is none of is set in a new one.
  const std::string &by() const;
  void setBy(const std::string &column);
  // The column SetValue sets.
  const std::string &column() const;
  void setColumn(const std::string &column);
  std::string columnOptions() const;

  void process() override;
  std::string failureMessage() const override;

protected:
  void onStart() override;
};

enum class PhTableBetween {
  Step,   // as the row before
  Linear, // on a straight line from one row to the next
  Smooth, // slow out of one and into the next
};

// A Table read as a curve: `y` for an `x` between its rows.
class PH_API PhTableCurveNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTableCurveNode();
  ~PhTableCurveNode() override;

  PhRef<PhTableResource> table() const;
  void setTable(PhRef<PhTableResource> table);
  // Empty: the numbers of the rows.
  const std::string &xColumn() const;
  void setXColumn(const std::string &column);
  const std::string &yColumn() const;
  void setYColumn(const std::string &column);
  std::string columnOptions() const;
  PhTableBetween between() const;
  void setBetween(PhTableBetween between);

  PhDiagnostic status() const;

  void process() override;

protected:
  void onStart() override;
};
