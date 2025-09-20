#pragma once

#include <string>

// Forward declare SDL_Window to avoid including the SDL header here.
struct SDL_Window;

class PhPlatformWindow {
public:
  // Create a window with specified properties.
  PhPlatformWindow(const std::string &title, int width, int height);
  ~PhPlatformWindow();

  // Disable copying to enforce unique ownership of the window resource.
  PhPlatformWindow(const PhPlatformWindow &) = delete;
  PhPlatformWindow &operator=(const PhPlatformWindow &) = delete;

  // Enable moving to allow transferring ownership.
  PhPlatformWindow(PhPlatformWindow &&other) noexcept;
  PhPlatformWindow &operator=(PhPlatformWindow &&other) noexcept;

  // Check if the window was created successfully.
  bool isValid() const;

  // Provide access to the underlying SDL handle for other libraries.
  SDL_Window *getNativeHandle() const;

private:
  SDL_Window *_window = nullptr;
};
