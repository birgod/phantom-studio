#include "cuegrid/PhCueGridEdits.hpp"

#include <algorithm>
#include <utility>

namespace PhCueGridEdits {
namespace {

template <typename T> bool has(const std::vector<T> &all, int at) {
  return at >= 0 && at < static_cast<int>(all.size());
}

template <typename Named>
bool isTaken(const std::vector<Named> &all, const std::string &name) {
  return std::ranges::find(all, name, &Named::name) != all.end();
}

// "Row 3", or the next that is free.
template <typename Named>
std::string freeName(const std::vector<Named> &all, const std::string &kind,
                     size_t number) {
  std::string name;
  do
    name = kind + " " + std::to_string(number++);
  while (isTaken(all, name));
  return name;
}

template <typename T> void shift(std::vector<T> &all, int from, int to) {
  const auto first = all.begin();
  if (from < to)
    std::rotate(first + from, first + from + 1, first + to + 1);
  else
    std::rotate(first + to, first + from, first + from + 1);
}

int placeFor(int at, size_t count) {
  const int last = static_cast<int>(count);
  return at < 0 || at > last ? last : at;
}

// `then` with one name for another, all else as it was typed.
void rename(std::string &then, const std::string &from, const std::string &to) {
  std::string made;
  size_t begin = 0;
  while (begin <= then.size()) {
    const size_t end = std::min(then.find(',', begin), then.size());
    std::string part = then.substr(begin, end - begin);
    const auto choices = phCueChoices(part);
    if (choices.size() == 1 && choices[0].what == from)
      part.replace(part.find(from), from.size(), to);
    if (begin > 0)
      made += ',';
    made += part;
    begin = end + 1;
  }
  then = std::move(made);
}

// These are said of whichever row it is, not of one with that name.
bool isWord(const std::string &name) {
  for (const char *word :
       {"next", "previous", "first", "last", "any", "other", "again", "stop"})
    if (name == word)
      return true;
  return false;
}

} // namespace

int addTrack(PhCueLayout &layout, int at, const std::string &name) {
  const int place = placeFor(at, layout.tracks.size());
  layout.tracks.insert(
      layout.tracks.begin() + place,
      {name.empty() ? freeName(layout.tracks, "Track", layout.tracks.size() + 1)
                    : name,
       {}});
  for (PhCueRow &row : layout.rows) {
    row.cells.resize(layout.tracks.size() - 1);
    row.cells.insert(row.cells.begin() + place, PhCueCell{});
  }
  return place;
}

int addRow(PhCueLayout &layout, int at, const std::string &name) {
  const int place = placeFor(at, layout.rows.size());
  PhCueRow row;
  row.name = name.empty() ? freeName(layout.rows, "Row", layout.rows.size() + 1)
                          : name;
  row.cells.resize(layout.tracks.size());
  layout.rows.insert(layout.rows.begin() + place, std::move(row));
  return place;
}

int duplicateRow(PhCueLayout &layout, int row) {
  if (!has(layout.rows, row))
    return -1;
  PhCueRow copy = layout.rows[static_cast<size_t>(row)];
  copy.name = freeName(layout.rows, copy.name.empty() ? "Row" : copy.name, 2);
  layout.rows.insert(layout.rows.begin() + row + 1, std::move(copy));
  return row + 1;
}

bool removeTrack(PhCueLayout &layout, int track) {
  if (!has(layout.tracks, track))
    return false;
  layout.tracks.erase(layout.tracks.begin() + track);
  for (PhCueRow &row : layout.rows)
    if (has(row.cells, track))
      row.cells.erase(row.cells.begin() + track);
  return true;
}

bool removeRow(PhCueLayout &layout, int row) {
  if (!has(layout.rows, row))
    return false;
  layout.rows.erase(layout.rows.begin() + row);
  return true;
}

bool moveTrack(PhCueLayout &layout, int from, int to) {
  if (from == to || !has(layout.tracks, from) || !has(layout.tracks, to))
    return false;
  shift(layout.tracks, from, to);
  for (PhCueRow &row : layout.rows) {
    row.cells.resize(layout.tracks.size());
    shift(row.cells, from, to);
  }
  return true;
}

bool moveRow(PhCueLayout &layout, int from, int to) {
  if (from == to || !has(layout.rows, from) || !has(layout.rows, to))
    return false;
  shift(layout.rows, from, to);
  return true;
}

bool renameTrack(PhCueLayout &layout, int track, const std::string &name) {
  if (!has(layout.tracks, track) ||
      layout.tracks[static_cast<size_t>(track)].name == name)
    return false;
  layout.tracks[static_cast<size_t>(track)].name = name;
  return true;
}

bool renameRow(PhCueLayout &layout, int row, const std::string &name) {
  if (!has(layout.rows, row))
    return false;
  const std::string before = layout.rows[static_cast<size_t>(row)].name;
  if (before == name)
    return false;
  layout.rows[static_cast<size_t>(row)].name = name;
  // Another of that name is the one that is meant from now on; and no name is
  // nothing to go by.
  if (before.empty() || name.empty() || isWord(before) ||
      isTaken(layout.rows, before))
    return true;
  for (PhCueRow &each : layout.rows) {
    rename(each.next.then, before, name);
    for (PhCueCell &cell : each.cells)
      rename(cell.next.then, before, name);
  }
  return true;
}

PhCueCell *cellAt(PhCueLayout &layout, int track, int row) {
  if (!has(layout.tracks, track) || !has(layout.rows, row))
    return nullptr;
  auto &cells = layout.rows[static_cast<size_t>(row)].cells;
  cells.resize(layout.tracks.size());
  return &cells[static_cast<size_t>(track)];
}

bool setCell(PhCueLayout &layout, int track, int row, PhCueCell cell) {
  PhCueCell *at = cellAt(layout, track, row);
  if (!at || *at == cell)
    return false;
  *at = std::move(cell);
  return true;
}

bool moveCell(PhCueLayout &layout, int fromTrack, int fromRow, int toTrack,
              int toRow, bool copy) {
  PhCueCell *from = cellAt(layout, fromTrack, fromRow);
  PhCueCell *to = cellAt(layout, toTrack, toRow);
  if (!from || !to || from == to || *from == *to)
    return false;
  if (copy)
    *to = *from;
  else
    std::swap(*from, *to);
  return true;
}

} // namespace PhCueGridEdits
