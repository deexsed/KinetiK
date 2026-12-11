float4 shade(float3 surfaceNormal, float4 baseColor, float4 lightDirectionAndAmbient)
{
    const float3 normal = surfaceNormal * rsqrt(max(dot(surfaceNormal, surfaceNormal), 1e-12));
    const float diffuse = saturate(dot(normal, lightDirectionAndAmbient.xyz));
    const float illumination = lerp(lightDirectionAndAmbient.w, 1.0, diffuse);
    return float4(baseColor.rgb * illumination, baseColor.a);
}

#ifndef KINETIK_SOLID_MESH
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

float4 PSMain(VertexOutput input) : SV_Target0
{
    return shade(input.Normal, Albedo.Sample(AlbedoSampler, input.UV) * Mesh.BaseColor, Mesh.LightDirectionAndAmbient);
}
#else
struct SolidModel
{
    float4 ClipFromModel[4];
    float4 NormalFromModel[3];
    float4 BaseColor;
};

[[vk::push_constant]] ConstantBuffer<SolidModel> Solid;

struct SolidVertexOutput
{
    float4 Position : SV_Position;
    [[vk::location(1)]] float3 Normal : NORMAL;
};

SolidVertexOutput VSSolid([[vk::location(0)]] float3 position : POSITION,
                         [[vk::location(2)]] float3 normal : NORMAL)
{
    SolidVertexOutput output;
    output.Position = Solid.ClipFromModel[0] * position.x +
                      Solid.ClipFromModel[1] * position.y +
                      Solid.ClipFromModel[2] * position.z +
                      Solid.ClipFromModel[3];
    output.Normal = Solid.NormalFromModel[0].xyz * normal.x +
                    Solid.NormalFromModel[1].xyz * normal.y +
                    Solid.NormalFromModel[2].xyz * normal.z;
    return output;
}

float4 PSSolid(SolidVertexOutput input) : SV_Target0
{
    const float3 magnitude = abs(input.Normal);
    const float largest = max(max(magnitude.x, magnitude.y), magnitude.z);
    const float3 normal = largest > 0.0 ? input.Normal / largest : 0.0;
    return shade(normal, float4(Solid.BaseColor.rgb, 1.0), float4(0.6, 0.0, 0.8, 0.2));
}
#endif
