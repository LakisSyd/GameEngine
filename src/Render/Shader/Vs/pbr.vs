// ============================================================
// pbr.vs — Вершинный шейдер для PBR
// ============================================================
#define NUM_LIGHTS 4
#define MAX_BONES 128

cbuffer MatrixBuffer : register(b0)
{
    matrix worldMatrix;
    matrix viewMatrix;
    matrix projectionMatrix;
};

cbuffer BoneTransforms : register(b8)
{
      row_major matrix boneTransforms[MAX_BONES];

};


cbuffer LightPositionBuffer : register(b1)
{
    float4 lightPosition[NUM_LIGHTS];
};

#include "../fog_common.hlsli"
#include "../normal_transform.hlsli"

float3 SafeNormalize(float3 value, float3 fallback)
{
    float lenSq = dot(value, value);
    return (lenSq > 0.000001f) ? value * rsqrt(lenSq) : fallback;
}

// ── Обновляем входную структуру ─────────────────────────────────────
struct VertexInputType
{
    float4 position  : POSITION;
    float2 tex       : TEXCOORD0;
    float3 normal    : NORMAL;
    float3 tangent   : TANGENT;
    float3 binormal  : BINORMAL;

    //  НОВОЕ: Веса костей (для skinning)
    // Используем TEXCOORD1-2, чтобы не конфликтовать с другими данными
    int4   boneIDs   : TEXCOORD1;
    float4 boneWeights : TEXCOORD2;
};

struct PixelInputType
{
    float4 position              : SV_POSITION;
    float2 tex                   : TEXCOORD0;
    float3 normal                : NORMAL;
    float3 tangent               : TANGENT;
    float3 binormal              : BINORMAL;
    float3 worldPos              : TEXCOORD5;
    // Явные каналы не вызывают ошибку интерполятора D3D11 на массивах.
    float4 lightVectorAndDistance0 : TEXCOORD6;
    float4 lightVectorAndDistance1 : TEXCOORD7;
    float4 lightVectorAndDistance2 : TEXCOORD8;
    float4 lightVectorAndDistance3 : TEXCOORD9;
    float  fogFactor             : FOG;
};

struct MorphDelta { float3 position; float3 normal; };
StructuredBuffer<MorphDelta> morphDeltas : register(t12);
cbuffer MorphConstants : register(b10)
{
    uint activeTargets;
    uint clothBase, clothEnabled, flapBase;
    float4 morphEntries[16]; // first element index, weight
    float4 clothMotion;
    float4 sectionMotion[4];
    float4 flapMotion[3];
};

PixelInputType PBRVertexShader(VertexInputType input, uint vertexId : SV_VertexID)
{
    PixelInputType output;
    input.position.w = 1.0f;
    [loop]
    for (uint target = 0; target < activeTargets; ++target)
    {
        float2 entry = morphEntries[target].xy;
        MorphDelta delta = morphDeltas[(uint)entry.x + vertexId];
        input.position.xyz += delta.position * entry.y;
        input.normal += delta.normal * entry.y;
    }

    [branch] if (clothEnabled != 0)
    {
        MorphDelta raw = morphDeltas[clothBase + vertexId];
        uint3 a = asuint(raw.position), b = asuint(raw.normal);
        float3 lo = f16tof32(a & 65535u), hi = f16tof32(a >> 16u);
        float3 lo2 = f16tof32(b & 65535u), hi2 = f16tof32(b >> 16u);
        float3 a0=float3(lo.x,hi.x,lo.y), a1=float3(hi.y,lo.z,hi.z);
        float3 a2=float3(lo2.x,hi2.x,lo2.y), a3=float3(hi2.y,lo2.z,hi2.z);
        if (clothEnabled >= 2)
            input.position.xyz += a0*sectionMotion[0].xyz + a1*sectionMotion[1].xyz
                                + a2*sectionMotion[2].xyz + a3*sectionMotion[3].xyz;
        else
            input.position.xyz += a0*clothMotion.x+a1*clothMotion.y+a2*clothMotion.z+a3*clothMotion.w;
    }

    [branch] if (clothEnabled == 3)
    {
        float3 w = morphDeltas[flapBase + vertexId].position;
        input.position.xyz += w.x*flapMotion[0].xyz + w.y*flapMotion[1].xyz + w.z*flapMotion[2].xyz;
    }

    float4 skinnedPos = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float3 skinnedNormal = float3(0.0f, 0.0f, 0.0f);
    float3 skinnedTangent = float3(0.0f, 0.0f, 0.0f);
    float3 skinnedBinormal = float3(0.0f, 0.0f, 0.0f);
    float totalWeight = 0.0f;
    bool hasValidBones = false;

    for (int i = 0; i < 4; i++)
    {
        int boneId = input.boneIDs[i];
        if (boneId < 0 || boneId >= MAX_BONES) continue;

        float weight = input.boneWeights[i];
        if (weight <= 0.0f) continue;

        hasValidBones = true;
        totalWeight += weight;
        matrix boneMat = boneTransforms[boneId];

        skinnedPos += mul(input.position, boneMat) * weight;

        float3x3 boneRot = (float3x3)boneMat;
        skinnedNormal += mul(input.normal, boneRot) * weight;
        skinnedTangent += mul(input.tangent, boneRot) * weight;
        skinnedBinormal += mul(input.binormal, boneRot) * weight;
    }

    // 🔥 ВАЖНО: Если нет валидных весов костей, используем оригинальные данные.
    // Не применяем boneTransforms[0] как fallback: для статичных PBR-моделей
    // слот b8 может содержать матрицы от предыдущей skinned-модели, что визуально
    // сдвигает/масштабирует меш относительно TransformComponent.
    if (hasValidBones && totalWeight > 0.0001f)
    {
        float invWeight = 1.0f / totalWeight;
        skinnedPos *= invWeight;
        skinnedNormal *= invWeight;
        skinnedTangent *= invWeight;
        skinnedBinormal *= invWeight;
    }

    float4 finalPos = hasValidBones ? skinnedPos : input.position;
    float3 finalNormal = hasValidBones ? skinnedNormal : input.normal;
    float3 finalTangent = hasValidBones ? skinnedTangent : input.tangent;
    float3 finalBinormal = hasValidBones ? skinnedBinormal : input.binormal;

    finalPos.w = 1.0f;


    float4 worldPos = mul(finalPos, worldMatrix);
    float4 viewPos  = mul(worldPos, viewMatrix);
    output.position = mul(viewPos, projectionMatrix);

    output.tex       = input.tex;
    output.worldPos  = worldPos.xyz;
    output.fogFactor = ComputeFogFactor(viewPos.z);

    float3x3 worldRot = (float3x3)worldMatrix;

    BuildWorldTangentBasis(
        finalNormal,
        finalTangent,
        finalBinormal,
        worldRot,
        output.normal,
        output.tangent,
        output.binormal);

    const float3 lightDelta0 = lightPosition[0].xyz - worldPos.xyz;
    const float3 lightDelta1 = lightPosition[1].xyz - worldPos.xyz;
    const float3 lightDelta2 = lightPosition[2].xyz - worldPos.xyz;
    const float3 lightDelta3 = lightPosition[3].xyz - worldPos.xyz;
    output.lightVectorAndDistance0 = float4(SafeNormalize(lightDelta0, float3(0.0f, -1.0f, 0.0f)), length(lightDelta0));
    output.lightVectorAndDistance1 = float4(SafeNormalize(lightDelta1, float3(0.0f, -1.0f, 0.0f)), length(lightDelta1));
    output.lightVectorAndDistance2 = float4(SafeNormalize(lightDelta2, float3(0.0f, -1.0f, 0.0f)), length(lightDelta2));
    output.lightVectorAndDistance3 = float4(SafeNormalize(lightDelta3, float3(0.0f, -1.0f, 0.0f)), length(lightDelta3));

    return output;
}
