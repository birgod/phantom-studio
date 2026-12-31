#pragma once

#include <render/PhTexturePool.hpp>

#include <chrono>
#include <thread>

// For a test that counts the pool's bytes: waits until what the cases before it
// in the process drew on is gone, which else goes while it counts. False if
// something is still held.
inline bool phWaitForEmptyTexturePool() {
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (PhTexturePool::bytes() > 0) {
    if (std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    PhTexturePool::dropUnused();
  }
  return true;
}
