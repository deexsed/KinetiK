struct VertexOutput
{
    float4 Position : SV_Position;
    float3 Color : COLOR0;
};

struct Triangle
{
    float4 Positions[3];
};

[[vk::push_constant]] ConstantBuffer<Triangle> Mesh;

VertexOutput VSMain(uint vertex : SV_VertexID)
{
    const float3 colors[] = {
        float3(0.12, 0.76, 0.94),
        float3(0.88, 0.23, 0.40),
        float3(0.96, 0.67, 0.17)
    };
    VertexOutput output;
    output.Position = Mesh.Positions[vertex];
    output.Color = colors[vertex];
    return output;
}

float4 PSMain(VertexOutput input) : SV_Target0
{
    return float4(input.Color, 1.0);
}
