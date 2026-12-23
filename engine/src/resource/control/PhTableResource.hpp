#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/PhResource.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Rows of values under named columns, which graphs read and write while they
// play: the notes of a melody, the moves of a robot, who has how many points.
//
// It is typed, or pasted from a spreadsheet, as text: a line of names, and a
// line for each row, cut by commas or tabs.
//
//   name, x, y
//   door, 0.5, 2
//   window, 1.5, 2.25
//
// A cell is a number, true or false, a list or an object in JSON, or a text;
// an empty one is nothing.
//
// What is saved is what it starts with. What is written to it while scenes play
// is only this run's, as with a Variables asset: when the last scene stops it
// is back at its start (`resetWhenStopped`), unless `keep` made what it is now
// that.
//
// Its cells are read and written from any thread.
class PH_API PhTableResource
    : public PhResource,
      public std::enable_shared_from_this<PhTableResource> {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTableResource();
  ~PhTableResource() override;

  // What it starts with, as text.
  std::string table() const;
  void setTable(const std::string &text);
  bool resetWhenStopped() const;
  void setResetWhenStopped(bool reset);

  // All below is of what it is now.
  std::vector<std::string> columns() const;
  std::string columnOptions() const; // one a line, for a dropdown
  int64_t rowCount() const;
  bool hasColumn(const std::string &column) const;

  // Nothing outside of it.
  PhVariant value(int64_t row, const std::string &column) const;
  // A row as an object by its columns, nothing left out of it but empty cells.
  PhVariant row(int64_t row) const;
  // The first row with this in the column; -1 for none.
  int64_t find(const std::string &column, const PhVariant &value) const;
  // The numbers of a column, 0 for a cell that has none.
  std::vector<double> numbers(const std::string &column) const;

  // These throw std::invalid_argument for a row or a column there is none of,
  // and for what no cell can hold.
  void setValue(int64_t row, const std::string &column, const PhVariant &value);
  // Many numbers of one column at once, each with its row; those of rows there
  // are none of are left out. Before that the table is given what it lacks of
  // `rows`, and one with no columns this one.
  void setNumbers(const std::string &column,
                  std::span<const std::pair<int64_t, double>> numbers,
                  int64_t rows = 0);
  // An object by columns, which leaves the others as they are, or a list in
  // their order.
  void setRow(int64_t row, const PhVariant &values);
  // At the end; the row it is. Of a table with no columns an object makes them.
  int64_t addRow(const PhVariant &values);
  void removeRow(int64_t row);
  // No rows; the columns stay.
  void clear();

  // Back at what it starts with.
  void reset();
  // What it is now is what it starts with from now on.
  void keep();

  // As it is now, as text.
  std::string current() const;
  void setCurrent(const std::string &text);
  bool isLive() const;
  // Rises whenever anything in it changes.
  uint64_t changes() const;

  // A scene starts, and stops, to play.
  static void sceneStarted();
  static void sceneStopped();
};
