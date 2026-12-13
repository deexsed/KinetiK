struct SceneMaterial
{
    float4 BaseColor;
    float4 EmissiveMetallic;
    // Roughness, normal scale, normal texture present, effective alpha cutoff.
    float4 RoughnessNormal;
};
[[vk::binding(0, 0)]] ConstantBuffer<SceneMaterial> Material;
[[vk::binding(1, 0)]] Texture2D<float4> BaseTexture;
[[vk::binding(5, 0)]] SamplerState BaseSampler;

float4 sampleBase(float2 uv, out uint coverage)
{
    const float4 base = BaseTexture.Sample(BaseSampler, uv) * Material.BaseColor;
    // The cutoff is zero for OPAQUE and BLEND. Equality survives MASK.
    coverage = base.a >= Material.RoughnessNormal.w ? 0xffffffffu : 0u;
    return base;
}
