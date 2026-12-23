#pragma once

#include "reflection/PhApi.hpp"

#include <string>

// A page that shows the controls of a panel (PhPanelPainter::json) and is
// touched, for a Web Page asset to serve (PhCanvasPageNode). Whole: it needs
// nothing else from the server.
//
// It POSTs JSON to its own address, always with `token`, which no page of
// another site knows, and a `session` of its own making:
//
//   {since: 12}                                what is new after that version;
//                                              the answer may take seconds
//   {events: "[[layer, phase, finger, x, y], ...]"}
//                                              phase d, m, u, c or w; x and y
//                                              0 to 1 across the control (of a
//                                              wheel, y is how far)
//   {layer: "...", text: "..."}                what was typed
//   {layer: "...", place: "...", text: "..."}  the same into one place of it
//
// and is answered {version, size: [w, h], order: [layer, ...], items: [{id, m,
// w, h, o, p, x, a, v, f, look}]}, the items being those that changed; or {}.
// An answer of 409 is one to a page of an earlier run: it loads itself anew.
PH_API std::string phPanelPageHtml(const std::string &title,
                                   const std::string &token);
