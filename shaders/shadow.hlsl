struct VertexInput
{
    [[vk::location(0)]] float3 Position : POSITION;
    [[vk::location(1)]] float4 LightColumn0 : TEXCOORD0;
    [[vk::location(2)]] float4 LightColumn1 : TEXCOORD1;
    [[vk::location(3)]] float4 LightColumn2 : TEXCOORD2;
    [[vk::location(4)]] float4 LightColumn3 : TEXCOORD3;
};

float4 projectLight(VertexInput input)
{
    return input.LightColumn0 * input.Position.x +
           input.LightColumn1 * input.Position.y +
           input.LightColumn2 * input.Position.z +
           input.LightColumn3;
}

float4 VSMain(VertexInput input) : SV_Position
{
    return projectLight(input);
}

#include "mesh_base.hlsli"

struct MaskOutput
{
    float4 Position : SV_Position;
    [[vk::location(0)]] float2 UV : TEXCOORD0;
};

MaskOutput VSMask(VertexInput input, [[vk::location(5)]] float2 uv : TEXCOORD4)
{
    MaskOutput output;
    output.Position = projectLight(input);
    output.UV = uv;
    return output;
}

uint PSMask(MaskOutput input) : SV_Coverage
{
    uint coverage;
    sampleBase(input.UV, coverage);
    return coverage;
}
