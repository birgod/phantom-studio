#pragma once

#include <cstdint>

// How a texture is sampled. Plain data rather than a GPU type, so a codec can
// say what a file asks for (a glTF sampler, an FBX texture's wrap) without
// knowing about the GPU or the texture resource that will apply it.
enum class PhTextureFilter : uint8_t { Nearest, Linear };

// What is sampled past the [0, 1] range. Repeat tiles the picture, so linear
// filtering blends each edge with the opposite one; ClampToEdge keeps a single
// picture's edges clean.
enum class PhTextureWrap : uint8_t { Repeat, ClampToEdge, MirroredRepeat };
