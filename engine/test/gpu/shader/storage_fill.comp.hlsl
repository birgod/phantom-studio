// Writes two 3D textures and a buffer in one go: each cell says where it is.

[[vk::image_format("rgba16f")]] RWTexture3D<float4> places : register(u0, space1);
[[vk::image_format("r16f")]] RWTexture3D<float> numbers : register(u1, space1);
RWByteAddressBuffer count : register(u2, space1);

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    uint3 size;
    places.GetDimensions(size.x, size.y, size.z);
    if (any(cell >= size))
        return;
    const uint number = cell.x + size.x * (cell.y + size.y * cell.z);
    places[cell] = float4(cell, -0.5);
    numbers[cell] = number;
    count.InterlockedAdd(0, 1);
}
