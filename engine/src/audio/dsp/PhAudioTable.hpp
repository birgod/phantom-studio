#pragma once

#include "reflection/PhApi.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

/**
 * @brief Numbers in rows, read and written a sample at a time
 *
 * A column of a Table while it is played, or a memory of a node's own. Whoever
 * has it reads and writes it as it likes: a number is the old or the new one,
 * never half of each, which is all a sound needs. How many there are never
 * changes; another length is another of these.
 */
class PhAudioTable {
private:
  static uint64_t next() {
    static std::atomic<uint64_t> last{0};
    return ++last;
  }

  // From 0 up to how many there are.
  double wrapped(double row) const {
    const auto count = static_cast<double>(numbers.size());
    row = std::fmod(row, count);
    if (row < 0.0)
      row += count;
    return row < count ? row : 0.0; // a hair below 0 is as good as there
  }

  // The row there is at a whole number, or -1.
  int64_t placeOf(double row, bool wrap) const {
    if (!std::isfinite(row))
      return -1;
    if (wrap)
      row = wrapped(row);
    return row >= 0.0 && row < static_cast<double>(numbers.size())
               ? static_cast<int64_t>(row)
               : -1;
  }

  void store(int64_t row, float value) {
    numbers[static_cast<size_t>(row)].store(value, std::memory_order_relaxed);
    mark(row);
  }

public:
  // Another for each there ever was.
  const uint64_t id = next();
  std::vector<std::atomic<float>> numbers;
  // A bit for each that a sound wrote and nobody took yet.
  std::vector<std::atomic<uint64_t>> fresh;

  // At least one.
  explicit PhAudioTable(size_t count)
      : numbers(std::max<size_t>(count, 1)),
        fresh((std::max<size_t>(count, 1) + 63) / 64) {}

  int64_t count() const { return static_cast<int64_t>(numbers.size()); }

  float at(int64_t row) const {
    return numbers[static_cast<size_t>(row)].load(std::memory_order_relaxed);
  }

  // What a sound can be, so that one gone astray can be brought back.
  static float held(double value) {
    return std::isfinite(value)
               ? static_cast<float>(std::clamp(value, -1e6, 1e6))
               : 0.0f;
  }

  // Between two rows it is on the line from one to the other. With `wrap` the
  // first follows the last; without, it goes on as the last is.
  float read(double row, bool wrap) const {
    if (!std::isfinite(row))
      return 0.0f;
    const int64_t last = count() - 1;
    row = wrap ? wrapped(row) : std::clamp(row, 0.0, static_cast<double>(last));
    const auto from = static_cast<int64_t>(row);
    const auto along = static_cast<float>(row - static_cast<double>(from));
    const float a = at(from);
    if (along == 0.0f)
      return a;
    return a + (at(from < last ? from + 1 : wrap ? 0 : last) - a) * along;
  }

  // In the nearest row. Without `wrap` there is nothing outside to write to.
  void write(double row, double value, bool wrap) {
    if (const int64_t to = placeOf(std::floor(row + 0.5), wrap); to >= 0)
      store(to, held(value));
  }

  // To what is there; between two rows, to each the more the nearer it is.
  void add(double row, double value, bool wrap) {
    const double low = std::floor(row);
    const double along = row - low;
    if (const int64_t to = placeOf(low, wrap); to >= 0)
      store(to, held(at(to) + value * (1.0 - along)));
    if (along > 0.0)
      if (const int64_t to = placeOf(low + 1.0, wrap); to >= 0)
        store(to, held(at(to) + value * along));
  }

  void mark(int64_t row) {
    fresh[static_cast<size_t>(row / 64)].fetch_or(uint64_t{1} << (row % 64),
                                                  std::memory_order_release);
  }

  // What was written since it was last asked, by row.
  std::vector<std::pair<int64_t, double>> takeFresh() {
    std::vector<std::pair<int64_t, double>> found;
    for (size_t word = 0; word < fresh.size(); ++word) {
      if (fresh[word].load(std::memory_order_relaxed) == 0)
        continue;
      uint64_t bits = fresh[word].exchange(0, std::memory_order_acquire);
      for (; bits != 0; bits &= bits - 1) {
        const auto row =
            static_cast<int64_t>(word * 64) + std::countr_zero(bits);
        found.emplace_back(row, at(row));
      }
    }
    return found;
  }

  // Not while it is played.
  void clear() {
    for (std::atomic<float> &number : numbers)
      number.store(0.0f, std::memory_order_relaxed);
  }
};
