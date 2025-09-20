#pragma once

#include "PhServer.hpp"

struct SDL_Window;
typedef struct SDL_GLContextState *SDL_GLContext;

class PhGraphicsServer : public PhServer {
  PH_CLASS(PhGraphicsServer, PhServer)
public:
  PhGraphicsServer();
  ~PhGraphicsServer();

  PH_METHOD_OVERRIDE(bool, initialize)
  PH_METHOD_OVERRIDE(void, finalize)

  PH_METHOD(void, render)

private:
  // Pointers to hold SDL resources, managed internally.
  SDL_Window *_window = nullptr;
  SDL_GLContext _glContext = nullptr;
};
