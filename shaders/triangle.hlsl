struct VertexInput
{
    [[vk::location(0)]] float3 Position : POSITION;
    [[vk::location(1)]] float2 UV : TEXCOORD0;
    [[vk::location(2)]] float3 Normal : NORMAL;
};

struct VertexOutput
{
    float4 Position : SV_Position;
    [[vk::location(0)]] float2 UV : TEXCOORD0;
    [[vk::location(1)]] float3 Normal : NORMAL;
};

struct Triangle
{
    float4 ProjectionColumns[4];
    float4 Translation;
    float4 BaseColor;
    float4 LightDirectionAndAmbient;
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
    output.Normal = vertex.Normal;
    return output;
}

float4 PSMain(VertexOutput input) : SV_Target0
{
    const float3 normal = input.Normal * rsqrt(max(dot(input.Normal, input.Normal), 1e-12));
    const float diffuse = saturate(dot(normal, Mesh.LightDirectionAndAmbient.xyz));
    const float illumination = lerp(Mesh.LightDirectionAndAmbient.w, 1.0, diffuse);
    const float4 baseColor = Albedo.Sample(AlbedoSampler, input.UV) * Mesh.BaseColor;
    return float4(baseColor.rgb * illumination, baseColor.a);
}
