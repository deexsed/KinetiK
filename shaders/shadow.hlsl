struct VertexInput
{
    [[vk::location(0)]] float3 Position : POSITION;
    [[vk::location(1)]] float4 LightColumn0 : TEXCOORD0;
    [[vk::location(2)]] float4 LightColumn1 : TEXCOORD1;
    [[vk::location(3)]] float4 LightColumn2 : TEXCOORD2;
    [[vk::location(4)]] float4 LightColumn3 : TEXCOORD3;
};

float4 VSMain(VertexInput input) : SV_Position
{
    return input.LightColumn0 * input.Position.x +
           input.LightColumn1 * input.Position.y +
           input.LightColumn2 * input.Position.z +
           input.LightColumn3;
}
