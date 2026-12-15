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
    float4 TowardCamera;
    float4 Sun;
};

[[vk::push_constant]] ConstantBuffer<SolidModel> Solid;

#include "mesh_base.hlsli"
[[vk::binding(2, 0)]] Texture2D<float4> MetallicRoughnessTexture;
[[vk::binding(3, 0)]] Texture2D<float4> NormalTexture;
[[vk::binding(4, 0)]] Texture2D<float4> EmissiveTexture;
[[vk::binding(5, 0)]] Texture2D<float4> OcclusionTexture;
[[vk::binding(7, 0)]] SamplerState MetallicRoughnessSampler;
[[vk::binding(8, 0)]] SamplerState NormalSampler;
[[vk::binding(9, 0)]] SamplerState EmissiveSampler;
[[vk::binding(10, 0)]] SamplerState OcclusionSampler;
[[vk::binding(0, 1)]] Texture2D<float> ShadowDepth;
[[vk::binding(1, 1)]] SamplerComparisonState ShadowSampler;

struct SolidVertexOutput
{
    float4 Position : SV_Position;
    [[vk::location(0)]] float2 UV : TEXCOORD0;
    [[vk::location(1)]] float3 Normal : NORMAL;
    [[vk::location(2)]] float4 Tangent : TANGENT;
    [[vk::location(3)]] nointerpolation float3 NormalX : TEXCOORD1;
    [[vk::location(4)]] nointerpolation float3 NormalY : TEXCOORD2;
    [[vk::location(5)]] nointerpolation float3 NormalZ : TEXCOORD3;
    [[vk::location(6)]] float3 LightPosition : TEXCOORD4;
    [[vk::location(7)]] nointerpolation float4 AlbedoTint : TEXCOORD5;
    [[vk::location(8)]] nointerpolation float3 SurfaceState : TEXCOORD6;
    [[vk::location(9)]] float3 Local : TEXCOORD7;
};

SolidVertexOutput VSSolid([[vk::location(0)]] float3 position : POSITION,
                         [[vk::location(1)]] float2 uv : TEXCOORD0,
                         [[vk::location(2)]] float3 normal : NORMAL,
                         [[vk::location(3)]] float4 tangent : TANGENT,
                         [[vk::location(4)]] float4 clipX : TEXCOORD1,
                         [[vk::location(5)]] float4 clipY : TEXCOORD2,
                         [[vk::location(6)]] float4 clipZ : TEXCOORD3,
                         [[vk::location(7)]] float4 clipW : TEXCOORD4,
                         [[vk::location(8)]] float4 normalX : TEXCOORD5,
                         [[vk::location(9)]] float4 normalY : TEXCOORD6,
                         [[vk::location(10)]] float4 normalZ : TEXCOORD7,
                         [[vk::location(11)]] float4 lightX : TEXCOORD8,
                         [[vk::location(12)]] float4 lightY : TEXCOORD9,
                         [[vk::location(13)]] float4 lightZ : TEXCOORD10,
                         [[vk::location(14)]] float4 lightW : TEXCOORD11,
                         [[vk::location(15)]] float4 albedoTint : TEXCOORD12)
{
    SolidVertexOutput output;
    output.Position = clipX * position.x + clipY * position.y + clipZ * position.z + clipW;
    output.NormalX = normalX.xyz;
    output.NormalY = normalY.xyz;
    output.NormalZ = normalZ.xyz;
    output.LightPosition = lightX.xyz * position.x + lightY.xyz * position.y + lightZ.xyz * position.z + lightW.xyz;
    output.UV = uv;
    output.Normal = normal;
    output.Tangent = tangent;
    output.AlbedoTint = albedoTint;
    output.SurfaceState = float3(normalX.w, normalY.w, normalZ.w);
    output.Local = position;
    return output;
}

float3 normalizedDirection(float3 vector)
{
    const float3 magnitude = abs(vector);
    const float largest = max(max(magnitude.x, magnitude.y), magnitude.z);
    vector = largest > 0.0 ? vector / largest : 0.0;
    return vector * rsqrt(max(dot(vector, vector), 1e-12));
}

float sunlight(float3 position)
{
    // The reference depth changes across a sloped receiver. Compute its plane
    // before divergent control flow so all fragments in the quad participate.
    const float3 plane = cross(ddx(position), ddy(position));
    const float edge = max(max(abs(position.x), abs(position.y)), abs(2.0 * position.z - 1.0));
    if (edge >= 1.0) return 1.0;
    const float2 uv = position.xy * 0.5 + 0.5;
    uint width, height;
    ShadowDepth.GetDimensions(width, height);
    const float2 size = float2(width, height);
    const float2 slope = abs(plane.z) > 0.0 ? -plane.xy / plane.z : 0.0;
    const float2 depthStep = 2.0 * clamp(slope, -1.0, 1.0) / size;

    // Pair adjacent comparisons of the separable [1, 2, 1] tent. Each linear
    // sample covers two rows and columns, including the fractional texel shift.
    const float2 f = frac(uv * size - 0.5);
    const float2 lo = 3.0 - 2.0 * f;
    const float2 hi = 1.0 + 2.0 * f;
    const float2 left = (f - 1.0) / lo - f;
    const float2 right = 1.0 + f / hi - f;
    float visibility = 0.0;
    [unroll] for (int y = 0; y < 2; ++y)
        [unroll] for (int x = 0; x < 2; ++x)
        {
            const float2 offset = float2(x ? right.x : left.x, y ? right.y : left.y);
            const float weight = (x ? hi.x : lo.x) * (y ? hi.y : lo.y);
            const float depth = position.z + dot(depthStep, offset) - 0.00002;
            visibility += weight * ShadowDepth.SampleCmpLevelZero(ShadowSampler, uv + offset / size, depth);
        }
    return lerp(visibility / 16.0, 1.0, smoothstep(0.9, 1.0, edge));
}

float4 PSSolid(SolidVertexOutput input, out uint coverage : SV_Coverage) : SV_Target0
{
    const float4 surface = sampleBase(input.UV, coverage);
    const float luminance = dot(surface.rgb, float3(0.2126, 0.7152, 0.0722));
    const bool masked = input.SurfaceState.x > 0.0;
    const float tint = input.AlbedoTint.a * (masked ? surface.a : 1.0);
    float3 base = tint > 0.0
        ? lerp(surface.rgb, input.AlbedoTint.rgb * (0.5 + 0.5 * luminance), tint)
        : surface.rgb;
    const float3 orm = MetallicRoughnessTexture.Sample(MetallicRoughnessSampler, input.UV).rgb;
    float visibility = orm.r;
    [branch] if (Material.Occlusion.y > 0.0 && Material.Occlusion.x > 0.0)
        visibility = OcclusionTexture.Sample(OcclusionSampler, input.UV).r;
    const float ambient = Solid.TowardCamera.w * lerp(1.0, visibility, Material.Occlusion.x);
    const float metallic = orm.b * Material.EmissiveMetallic.w;
    float roughness = max(0.08, orm.g * Material.RoughnessNormal.x);
    const float3 lamp = Material.EmissiveMetallic.rgb;
    const float3 lens = EmissiveTexture.Sample(EmissiveSampler, input.UV).rgb;
    float3 emissive = lens * lamp;
    float shimmer = 0;
    if (masked)
    {
        const float power = input.SurfaceState.x - 1.0;
        const float signal = frac(input.SurfaceState.y) * 4.0 - 1.0;
        if (lamp.g > lamp.r && lamp.g > lamp.b)
            emissive *= saturate(-signal) * saturate(power);
        else if (lamp.r > 2.0 * lamp.g)
            emissive *= (0.48 + 1.8 * saturate(signal)) * saturate(power);
        else
            emissive *= lamp.b > lamp.r ? saturate(power - 1.0) : saturate(power);

        // Scorch marks in object space stay attached through turns and reset on repair.
        const float damage = frac(input.SurfaceState.z) * 2.0;
        const float3 p = input.Local;
        const float grain = sin(31*p.x + 22*p.z) * sin(18*p.y - 37*p.z);
        const float coating = (floor(input.SurfaceState.z) - 127.0) / 127.0;
        const float deposit = saturate(1.2 - p.y + grain * .16) * (1.0 - saturate(lamp.r + lamp.g + lamp.b));
        const float dust = saturate(-coating) * deposit;
        const float wet = saturate(coating) * saturate(deposit + surface.a * .25);
        base = lerp(base, float3(.24, .16, .095), dust * .42) * (1.0 - .23 * wet);
        roughness = lerp(lerp(roughness, .86, dust), .14, wet);
        // Heat ripples affect the reflections on the cooling deck only.
        const float phase = floor(input.SurfaceState.y);
        if (phase > 0 && p.z > .96 && p.y > .6)
            shimmer = .045 * sin(46*p.x + 17*p.z + phase * .02464) *
                      smoothstep(.6, .75, p.y) * (1.0 - smoothstep(.48, .68, abs(p.x)));
        const float spots = length(float2(abs(p.x) - 0.62, p.z - 0.89)) + 0.046 * grain;
        const float soot = saturate(damage * 0.55 + smoothstep(0.24, 0.8, damage) *
            (1 - smoothstep(0.12, 0.62, spots)) + step(0.999, damage) * 0.4);
        base = lerp(base, float3(0.021, 0.019, 0.018), soot);
        roughness = lerp(roughness, 0.91, soot);
    }

    float3 localNormal = normalizedDirection(input.Normal);
    if (Material.RoughnessNormal.z > 0.0 && abs(input.Tangent.w) > 0.5)
    {
        const float3 tangent = normalizedDirection(input.Tangent.xyz - localNormal * dot(localNormal, input.Tangent.xyz));
        const float3 bitangent = cross(localNormal, tangent) * sign(input.Tangent.w);
        const float3 sampleNormal = NormalTexture.Sample(NormalSampler, input.UV).xyz * 2.0 - 1.0;
        const float3 perturbation = normalizedDirection(float3(sampleNormal.xy * Material.RoughnessNormal.y, sampleNormal.z));
        localNormal = tangent * perturbation.x + bitangent * perturbation.y + localNormal * perturbation.z;
    }
    localNormal.x += shimmer;
    const float3 worldNormal = normalizedDirection(input.NormalX * localNormal.x +
        input.NormalY * localNormal.y + input.NormalZ * localNormal.z);

    const float3 light = Solid.Sun.xyz;
    const float3 view = normalizedDirection(Solid.TowardCamera.xyz);
    const float3 halfway = normalizedDirection(light + view);
    const float nDotL = saturate(dot(worldNormal, light));
    const float nDotV = saturate(dot(worldNormal, view));
    const float nDotH = saturate(dot(worldNormal, halfway));
    const float vDotH = saturate(dot(view, halfway));
    const float alpha = roughness * roughness;
    const float alpha2 = alpha * alpha;
    const float distributionTerm = nDotH * nDotH * (alpha2 - 1.0) + 1.0;
    const float distribution = alpha2 / max(3.14159265 * distributionTerm * distributionTerm, 1e-6);
    const float visibilityTerm = (roughness + 1.0) * (roughness + 1.0) * 0.125;
    const float geometry = nDotV / max(lerp(nDotV, 1.0, visibilityTerm), 1e-6) *
                           nDotL / max(lerp(nDotL, 1.0, visibilityTerm), 1e-6);
    const float3 f0 = lerp(0.04, base, metallic);
    const float3 fresnel = f0 + (1.0 - f0) * pow(1.0 - vDotH, 5.0);
    const float3 specular = distribution * geometry * fresnel / max(4.0 * nDotL * nDotV, 1e-5);
    const float3 diffuse = base * (1.0 - metallic) * (1.0 - fresnel) / 3.14159265;
    const float irradiance = nDotL * Solid.Sun.w * sunlight(input.LightPosition);
    return float4(base * ambient + (diffuse + specular) * irradiance + emissive, masked ? 1.0 : surface.a);
}
#endif
