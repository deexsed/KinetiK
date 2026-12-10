struct VertexInput
{
    [[vk::location(0)]] float3 Position : POSITION;
    [[vk::location(1)]] float4 Color : COLOR0;
};

struct VertexOutput
{
    float4 Position : SV_Position;
    [[vk::location(0)]] float4 Color : COLOR0;
};

struct CameraProjection
{
    float4 Columns[4];
};

[[vk::push_constant]] ConstantBuffer<CameraProjection> Camera;

VertexOutput VSMain(VertexInput vertex)
{
    VertexOutput output;
    output.Position = Camera.Columns[0] * vertex.Position.x +
                      Camera.Columns[1] * vertex.Position.y +
                      Camera.Columns[2] * vertex.Position.z +
                      Camera.Columns[3];
    output.Color = vertex.Color;
    return output;
}

float4 PSMain(VertexOutput input) : SV_Target0
{
    return input.Color;
}
