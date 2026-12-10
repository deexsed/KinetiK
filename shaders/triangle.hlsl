struct VertexInput
{
    [[vk::location(0)]] float3 Position : POSITION;
    [[vk::location(1)]] float2 UV : TEXCOORD0;
};

struct VertexOutput
{
    float4 Position : SV_Position;
    [[vk::location(0)]] float2 UV : TEXCOORD0;
    [[vk::location(1)]] float4 Color : COLOR0;
};

struct Triangle
{
    float4 ProjectionColumns[4];
    float4 Translation;
    float4 Tint;
};

[[vk::push_constant]] ConstantBuffer<Triangle> Mesh;
[[vk::binding(0, 0)]] Texture2D<float4> Albedo;
[[vk::binding(1, 0)]] SamplerState AlbedoSampler;

VertexOutput VSMain(VertexInput vertex)
{
    const float3 position = vertex.Position + Mesh.Translation.xyz;
    VertexOutput output;
    output.Position = Mesh.ProjectionColumns[0] * position.x +
                      Mesh.ProjectionColumns[1] * position.y +
                      Mesh.ProjectionColumns[2] * position.z +
                      Mesh.ProjectionColumns[3];
    output.UV = vertex.UV;
    output.Color = Mesh.Tint;
    return output;
}

float4 PSMain(VertexOutput input) : SV_Target0
{
    return Albedo.Sample(AlbedoSampler, input.UV) * input.Color;
}
