#pragma once

#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

class PhLayer;

// How a picture that is not of a layer's shape meets it.
//
// `Fill` covers the layer with the middle of the picture, cutting off what
// overhangs. `Fit` shows all of it and leaves the rest of the layer empty.
// `Stretch` shows all of it over the whole layer, out of proportion. Of one
// shape, all three are the same.
enum class PhPictureFit { Fill, Fit, Stretch };

// The pixels a layer covers on the canvas it is drawn into: its size, scaled by
// whatever lies between it and the canvas, and not by where the canvas sits.
PH_API PhVector2f phLayerPixels(PhLayer &node);

// The size to ask for a camera's picture in, before rounding. Fill's is of the
// layer's shape -- the camera's scene crops the frame to it -- and Fit's and
// Stretch's of the frame's, so that they are the whole frame. With as many
// pixels as the layer covers, or those of the camera. 0 by 0 for a layer of no
// size.
PH_API PhVector2f phCameraPictureSize(const PhVector2f &layer,
                                      PhVector2f camera, PhPictureFit fit,
                                      bool inLayerPixels);

// Where on a layer a whole picture goes that is to fit into it
// (PhTextureProvider2d::contentRect).
PH_API PhRectf phFitRect(const PhVector2f &layer, const PhVector2f &picture);
// Which part of a picture covers the layer (PhTextureProvider2d::sourceRect).
PH_API PhRectf phFillRect(const PhVector2f &layer, const PhVector2f &picture);