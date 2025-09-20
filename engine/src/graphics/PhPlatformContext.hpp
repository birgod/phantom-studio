#pragma once

#include <SDL3/SDL_video.h> // For SDL_GLContext

// Forward declare PhPlatformWindow to avoid including the full header here.
class PhPlatformWindow;

class PhPlatformContext {
public:
  // Create a context for a given window.
  explicit PhPlatformContext(const PhPlatformWindow &window);
  ~PhPlatformContext();

  // Disable copying to prevent duplicate resource ownership.
  PhPlatformContext(const PhPlatformContext &) = delete;
  PhPlatformContext &operator=(const PhPlatformContext &) = delete;

  // Enable moving for efficient transfers of ownership.
  PhPlatformContext(PhPlatformContext &&other) noexcept;
  PhPlatformContext &operator=(PhPlatformContext &&other) noexcept;

  // Provide access to the underlying SDL handle.
  SDL_GLContext getNativeHandle() const;

private:
  SDL_GLContext _glContext = nullptr;
};
