#pragma once

#include "PhApi.hpp"
#include <memory>

// Forward declarations
class PhPlatformWindow;
struct SDL_GLContextState;

class PH_API PhPlatformContext {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // Create a context for a given window.
  explicit PhPlatformContext(const PhPlatformWindow &window);
  ~PhPlatformContext();

  // Disable copying to prevent duplicate resource ownership.
  PhPlatformContext(const PhPlatformContext &) = delete;
  PhPlatformContext &operator=(const PhPlatformContext &) = delete;

  // Enable moving for efficient transfers of ownership.
  PhPlatformContext(PhPlatformContext &&) noexcept;
  PhPlatformContext &operator=(PhPlatformContext &&) noexcept;

  // Provide access to the underlying SDL handle.
  SDL_GLContextState *getNativeHandle() const;

  // Context operations
  bool isValid() const;
  bool makeCurrent(const PhPlatformWindow &window);
  void swapBuffers(const PhPlatformWindow &window);
};
