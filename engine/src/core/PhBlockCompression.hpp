#pragma once

#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"

// CPU decompression of the 4x4 block formats, for GPUs that cannot sample them.
// Desktop GPUs carry BC; plenty of embedded ones (Mali, VideoCore) do not, and
// a video frame that arrived compressed still has to reach the screen there.
//
// The decision belongs to whoever knows the device (PhTextureResource asks
// PhGpuDevice::supportsTextureFormat), not to whoever produced the blocks: a
// decoder plugin should return blocks and stay out of it.
//
// The output is RGBA8, or RGBA16F for BC6H, whose blocks hold light; its
// mipmaps are the source's, decompressed too. It matches what the GPU would
// sample, including BC3_YCoCg's transform
// back to RGB -- the same one shader/ycocg_resolve.frag.hlsl performs.
PH_API bool phDecompressBlockImage(const PhImage &source, PhImage &destination);
