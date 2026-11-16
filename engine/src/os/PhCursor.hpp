#pragma once

#include "reflection/PhApi.hpp"

// Semantic, frontend-agnostic cursor shapes. The engine decides *intent*
// (e.g. a gizmo handle wants a diagonal resize cursor); each frontend applies
// it with its native API (Qt: QCursor, standalone: SDL system cursors).
enum class PhCursorShape {
  Default,
  Move,
  Rotate,
  ResizeNWSE,
  ResizeNESW,
  ResizeH,
  ResizeV,
};

// OS-level cursor control for SDL-owned windows (standalone / headless GUI).
// No-op when the SDL video subsystem is not initialized.
namespace PhCursor {
PH_API void set(PhCursorShape shape);
PH_API void reset();
} // namespace PhCursor
