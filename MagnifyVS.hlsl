cbuffer SceneConstantBuffer : register(b0)
{
    float4x4 orthProjMatrix;
    float2 mousePosition;
    float2 resolution;
    float time;
    uint renderMode;
    uint laneSize;
    float4 padding[10];
};

struct PSInput
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD;
};

PSInput main(float4 position : POSITION, float2 uv : TEXCOORD)
{
    PSInput result;

    result.position = mul(position, orthProjMatrix);
    result.uv = uv;

    return result;
}
