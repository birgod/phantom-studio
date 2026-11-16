#include "math/PhAssignment.hpp"

#include <limits>

std::vector<int>
phCheapestAssignment(const std::vector<std::vector<float>> &cost) {
  const int rows = static_cast<int>(cost.size());
  const int columns = rows ? static_cast<int>(cost[0].size()) : 0;
  constexpr float kInfinity = std::numeric_limits<float>::infinity();
  std::vector<float> u(static_cast<size_t>(rows) + 1, 0.0f);
  std::vector<float> v(static_cast<size_t>(columns) + 1, 0.0f);
  std::vector<int> rowOf(static_cast<size_t>(columns) + 1, 0);
  std::vector<int> way(static_cast<size_t>(columns) + 1, 0);
  for (int row = 1; row <= rows; ++row) {
    rowOf[0] = row;
    int column = 0;
    std::vector<float> least(static_cast<size_t>(columns) + 1, kInfinity);
    std::vector<char> used(static_cast<size_t>(columns) + 1, 0);
    do {
      used[column] = 1;
      const int current = rowOf[column];
      float delta = kInfinity;
      int next = 0;
      for (int j = 1; j <= columns; ++j) {
        if (used[j])
          continue;
        const float reduced = cost[current - 1][j - 1] - u[current] - v[j];
        if (reduced < least[j]) {
          least[j] = reduced;
          way[j] = column;
        }
        if (least[j] < delta) {
          delta = least[j];
          next = j;
        }
      }
      for (int j = 0; j <= columns; ++j) {
        if (used[j]) {
          u[rowOf[j]] += delta;
          v[j] -= delta;
        } else {
          least[j] -= delta;
        }
      }
      column = next;
    } while (rowOf[column] != 0);
    do {
      const int previous = way[column];
      rowOf[column] = rowOf[previous];
      column = previous;
    } while (column != 0);
  }
  std::vector<int> columnOf(static_cast<size_t>(rows), -1);
  for (int j = 1; j <= columns; ++j)
    if (rowOf[j] > 0)
      columnOf[rowOf[j] - 1] = j - 1;
  return columnOf;
}
