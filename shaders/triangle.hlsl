struct VertexOutput
{
    float4 Position : SV_Position;
    float4 Color : COLOR0;
};

struct Triangle
{
    float4 ProjectionColumns[4];
    float4 Positions[3];
    float4 Tint;
};

[[vk::push_constant]] ConstantBuffer<Triangle> Mesh;

VertexOutput VSMain(uint vertex : SV_VertexID)
{
    const float4 position = Mesh.Positions[vertex];
    VertexOutput output;
    output.Position = Mesh.ProjectionColumns[0] * position.x +
                      Mesh.ProjectionColumns[1] * position.y +
                      Mesh.ProjectionColumns[2] * position.z +
                      Mesh.ProjectionColumns[3] * position.w;
    output.Color = Mesh.Tint;
    return output;
}

float4 PSMain(VertexOutput input) : SV_Target0
{
    return input.Color;
}
