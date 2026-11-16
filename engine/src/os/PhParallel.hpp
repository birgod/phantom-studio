#pragma once

#include "os/PhThread.hpp"

#include <algorithm>
#include <thread>
#include <vector>

// `work(firstRow, lastRow)` over the rows of a picture, on this thread and a
// few others. Below a quarter of a megapixel a thread costs more than it
// brings. The threads are made for the call: this is for work done per frame or
// per scan, whose own cost is far above that of starting them.
template <typename Work> void phParallelRows(int width, int height, Work work) {
  constexpr int kFewestPixelsToShare = 250000;
  const int shares =
      width * height < kFewestPixelsToShare
          ? 1
          : std::min(static_cast<int>(PhThread::backgroundComputeThreads()),
                     height);
  std::vector<std::jthread> others;
  others.reserve(static_cast<size_t>(std::max(shares - 1, 0)));
  for (int i = 1; i < shares; ++i)
    others.emplace_back(work, height * i / shares, height * (i + 1) / shares);
  work(0, height / std::max(shares, 1));
}
