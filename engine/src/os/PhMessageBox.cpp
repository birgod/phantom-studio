#include "os/PhMessageBox.hpp"

#include <SDL3/SDL_messagebox.h>

bool phShowError(const std::string &title, const std::string &text) {
  return SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(),
                                  text.c_str(), nullptr);
}