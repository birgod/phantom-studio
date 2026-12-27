#ifndef PH_LIGHT_ALL_ROUND_HLSLI
#define PH_LIGHT_ALL_ROUND_HLSLI

// The light from all round on what has no side, such as smoke. After
// lighting.hlsli and an irradianceMap with its irradianceSmp.
float3 phFromAllRound()
{
    if (!phHasEnvironment())
        return ambientColor.rgb;
    static const float3 kWays[6] = {float3(1, 0, 0), float3(-1, 0, 0), float3(0, 1, 0),
                                    float3(0, -1, 0), float3(0, 0, 1), float3(0, 0, -1)};
    float3 sum = 0.0;
    for (int i = 0; i < 6; ++i)
        sum += irradianceMap.SampleLevel(irradianceSmp, phEnvEquirectangularUv(kWays[i]), 0).rgb;
    return sum / 6.0 * environmentTint.rgb * environmentParams.x;
}

#endif // PH_LIGHT_ALL_ROUND_HLSLI
