#pragma once

#include <gpu/PhGpuTexture.hpp>

#include <memory>
#include <string>

#include <IOSurface/IOSurfaceRef.h>

// Where Syphon's frames and the engine's textures meet.
//
// A Syphon frame *is* an IOSurface: a server draws into one, and its clients
// look it up by ID and read it. Metal makes a texture of an IOSurface's memory
// directly, and so does the engine (PhGpuExternalTexture::MetalPixelBuffer) --
// so where Spout needs a bridge texture and a copy on each side, here there is
// neither. A server's frames are composited straight into its surface, and a
// client's frames are sampled straight out of the surface it was sent.
//
// What that leaves out is any ordering between the two processes: Syphon has
// none to offer, only a "new frame" message after the fact. A client reading
// the surface while the server draws the next frame into it can show some of
// each, which is the same for every Syphon application -- the framework's own
// Metal and OpenGL servers draw into the one surface they publish.
namespace PhSyphonSurface {

// Whether this engine can open a surface at all: it runs SDL's metal driver,
// carrying the patch that opens shared textures. Asked by the plugin once and
// by everything that would otherwise fail later and less clearly.
bool available();
// Why not, when available() is false.
std::string unavailableReason();

// The engine's texture over `surface`, used with `usage`. Syphon's surfaces
// are always 32-bit BGRA, which is what the texture is. Null when the engine
// refuses it.
std::unique_ptr<PhGpuTexture> open(IOSurfaceRef surface,
                                   PhGpuTextureUsage usage);

} // namespace PhSyphonSurface
