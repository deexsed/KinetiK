[[vk::input_attachment_index(0)]] [[vk::binding(0, 0)]] SubpassInput<float4> Scene;
struct ToneSettings
{
    float4 Exposure;
};
[[vk::push_constant]] ConstantBuffer<ToneSettings> Settings;

float4 VSMain(uint index : SV_VertexID) : SV_Position
{
    return float4(index == 1 ? 3.0 : -1.0, index == 2 ? 3.0 : -1.0, 0.0, 1.0);
}

float4 PSMain() : SV_Target0
{
    // Keep midtones linear and compress highlights by the peak channel to preserve hue.
    // The sRGB output attachment performs the transfer function once.
    const float4 scene = Scene.SubpassLoad() * float4(Settings.Exposure.xxx, 1.0);
    const float peak = max(scene.r, max(scene.g, scene.b));
    const float excess = max(peak - 0.5, 0.0);
    const float mapped = 0.5 + 0.5 * excess / (0.5 + excess);
    return float4(scene.rgb * (mapped / max(0.5, peak)), scene.a);
}
