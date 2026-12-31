// Smoke as PhSmokeRecord packs it, back in a texture: the box in blocks of 8
// cells a side, of which only those that hold something are there.

ByteAddressBuffer record : register(t0, space0);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> cells : register(u0, space1);

cbuffer Params : register(b0, space2)
{
    uint3 size; // of the texture
    uint table; // where in the record, in words, each block is found
};

// Written as its root, for what is thin to be told apart as well.
float bytesOf(uint word, uint which)
{
    const float root = float((record.Load(word * 4) >> (which * 8)) & 0xffu) / 255.0;
    return root * root;
}

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    if (any(cell >= size))
        return;
    const uint3 blocks = (size + 7) / 8;
    const uint3 block = cell / 8;
    const uint at = record.Load((table + block.x + blocks.x * (block.y + blocks.y * block.z)) * 4);
    if (at == 0) {
        cells[cell] = 0.0;
        return;
    }
    const uint3 in8 = cell % 8;
    const uint which = in8.x + 8 * (in8.y + 8 * in8.z);
    // Whether each cell has a colour of its own; then the most there is of
    // each. Otherwise rgb is what goes with an a of 1.
    const bool isColored = record.Load(at * 4) != 0;
    const float4 most = asfloat(record.Load4(at * 4 + 4));
    const uint first = at + 5;
    if (isColored) {
        const uint word = first + which;
        cells[cell] = most * float4(bytesOf(word, 0), bytesOf(word, 1), bytesOf(word, 2), bytesOf(word, 3));
    } else {
        const float much = most.a * bytesOf(first + which / 4, which % 4);
        cells[cell] = float4(most.rgb * much, much);
    }
}
