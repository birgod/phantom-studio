#pragma once

#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"

// CPU conversion of the YUV formats (phIsYuvFormat) to RGBA8, for consumers
// that read pixels -- a thumbnail, a graph node -- rather than sample a
// texture. The texture path converts on the GPU instead (PhYuvResolver), with
// the same matrix and range: the ones the image carries in yuvEncoding().
PH_API bool phConvertYuvImage(const PhImage &source, PhImage &destination);
