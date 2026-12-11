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

float4 projectPosition(float3 position)
{
    position += Mesh.Translation.xyz;
    return Mesh.ProjectionColumns[0] * position.x +
           Mesh.ProjectionColumns[1] * position.y +
           Mesh.ProjectionColumns[2] * position.z +
           Mesh.ProjectionColumns[3];
}

VertexOutput VSMain(VertexInput vertex)
{
    VertexOutput output;
    output.Position = projectPosition(vertex.Position);
    output.UV = vertex.UV;
    output.Normal = vertex.Normal;
    return output;
}

float4 shade(float3 surfaceNormal, float4 baseColor)
{
    const float3 normal = surfaceNormal * rsqrt(max(dot(surfaceNormal, surfaceNormal), 1e-12));
    const float diffuse = saturate(dot(normal, Mesh.LightDirectionAndAmbient.xyz));
    const float illumination = lerp(Mesh.LightDirectionAndAmbient.w, 1.0, diffuse);
    return float4(baseColor.rgb * illumination, baseColor.a);
}

float4 PSMain(VertexOutput input) : SV_Target0
{
    return shade(input.Normal, Albedo.Sample(AlbedoSampler, input.UV) * Mesh.BaseColor);
}

struct SolidVertexOutput
{
    float4 Position : SV_Position;
    [[vk::location(1)]] float3 Normal : NORMAL;
};

SolidVertexOutput VSSolid([[vk::location(0)]] float3 position : POSITION,
                         [[vk::location(2)]] float3 normal : NORMAL)
{
    SolidVertexOutput output;
    output.Position = projectPosition(position);
    output.Normal = normal;
    return output;
}

float4 PSSolid(SolidVertexOutput input) : SV_Target0
{
    return shade(input.Normal, float4(Mesh.BaseColor.rgb, 1.0));
}
