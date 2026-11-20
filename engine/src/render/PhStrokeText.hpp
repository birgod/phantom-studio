#pragma once

#include "core/PhColor.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <string_view>

class PhPrimitiveBatch;

// Text drawn as lines, for what the editor draws over a view (a label on a
// box): no font, no texture, the same constant-width lines every gizmo is
// made of. Digits, lower-case letters (capitals are drawn as them), space and
// # . , : - / _ + % ( ); anything else is a gap.
//
// A glyph is 4 units wide and 8 high -- descenders from 0, the baseline at 2,
// lower case to 6, digits and ascenders to 8 -- and the next starts 6 units
// on. `origin` is the first glyph's bottom-left (0, 0), `right` and `up` one
// unit across and up, in the batch's space.

// How many units across `text` is.
PH_API float phStrokeTextWidth(std::string_view text);

PH_API void phAddStrokeText(PhPrimitiveBatch &batch, const PhVector3f &origin,
                            const PhVector3f &right, const PhVector3f &up,
                            std::string_view text, float widthPx,
                            const PhColor &color);

// A label over a 2D view (z = 0, y up), upright and `heightPx` tall on screen
// whatever the zoom, on a dark backdrop so it reads over a picture: its
// bottom-left at `at`, or its top-left when `below`.
PH_API void phAddStrokeLabel2d(PhPrimitiveBatch &batch, const PhVector2f &at,
                               std::string_view text, float heightPx,
                               float worldPerPixel, const PhColor &color,
                               bool below = false);
