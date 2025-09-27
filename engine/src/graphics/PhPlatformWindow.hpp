#pragma once

#include "PhApi.hpp"
#include <memory>
#include <string>

// Forward declare SDL_Window to avoid including the SDL header here.
struct SDL_Window;

class PH_API PhPlatformWindow {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // Create a window with specified properties.
  PhPlatformWindow(const std::string &title, int width, int height);
  ~PhPlatformWindow();

  // Disable copying to enforce unique ownership of the window resource.
  PhPlatformWindow(const PhPlatformWindow &) = delete;
  PhPlatformWindow &operator=(const PhPlatformWindow &) = delete;

  // Enable moving to allow transferring ownership.
  PhPlatformWindow(PhPlatformWindow &&) noexcept;
  PhPlatformWindow &operator=(PhPlatformWindow &&) noexcept;

  // Check if the window was created successfully.
  bool isValid() const;

  // Provide access to the underlying SDL handle for other libraries.
  SDL_Window *getNativeHandle() const;

  // Window properties
  int getWidth() const;
  int getHeight() const;
  const std::string &getTitle() const;

  // Window operations
  void setTitle(const std::string &title);
  void resize(int width, int height);
  void show();
  void hide();
};
