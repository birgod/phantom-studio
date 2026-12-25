[[vk::image_format("rgba8")]] RWTexture2D<unorm float4> picture : register(u0, space1);

[numthreads(8, 8, 1)]
void main(uint3 cell : SV_DispatchThreadID)
{
    uint2 size;
    picture.GetDimensions(size.x, size.y);
    if (all(cell.xy < size))
        picture[cell.xy] = float4(cell.xy / 255.0, 1.0, 1.0);
}
