#ifndef _HESTIA_SCREEN_TRACE_HLSL_
#define _HESTIA_SCREEN_TRACE_HLSL_

#include "Screen.hlsl"

// 今の深度の中でレイを進め、当たった点の色を前フレームの画像から読む。
// 使う Pass は、Input に SceneDepth、MotionVector、PreviousSceneColor を書く

struct ScreenHit
{
    bool hit;
    float2 uv;
};

// 見えている面から、レイがどれだけ奥にいるかを返す。負なら手前にいる
float GetDepthBehindSurface(float3 position)
{
    const float sceneDepth = SceneDepth.SampleLevel(ClampPointSampler, position.xy, 0).x;
    return GetViewDepth(position.z) - GetViewDepth(sceneDepth);
}

// origin から direction へ、画面上で等間隔に進む。jitter は 0～1 で、最初の一歩をずらす
ScreenHit TraceScreen(float3 origin, float3 direction, float maxDistance, uint stepCount, float jitter)
{
    ScreenHit result;
    result.hit = false;
    result.uv = 0.0f;

    // 視点の後ろまで伸びるレイは、手前で切る
    const float4 startClip = mul(float4(origin, 1.0f), viewProjection);
    float4 endClip = mul(float4(origin + direction * maxDistance, 1.0f), viewProjection);
    const float nearest = startClip.w * 0.1f;
    if (endClip.w < nearest)
        endClip = lerp(startClip, endClip, (startClip.w - nearest) / (startClip.w - endClip.w));

    // 深度は画面上の位置に対して直線的に変わるので、UV と深度をまとめて補間できる
    const float3 start = float3(GetScreenUV(startClip), startClip.z / startClip.w);
    float3 delta = float3(GetScreenUV(endClip), endClip.z / endClip.w) - start;
    if (all(abs(delta.xy) < 0.0001f))
        return result;

    // 画面の外は探さない
    const float2 safeDelta = select(abs(delta.xy) < 0.00001f, 0.00001f, delta.xy);
    const float2 limits = (select(safeDelta > 0.0f, 1.0f, 0.0f) - start.xy) / safeDelta;
    delta *= saturate(min(limits.x, limits.y));

    float previousT = 0.0f;
    bool wasInFront = true;
    for (uint index = 0; index < stepCount; ++index)
    {
        const float t = (index + jitter) / stepCount;
        const float3 position = start + delta * t;
        if (position.z >= 1.0f)
            return result;

        // 面の手前から奥へ移った区間だけを調べる
        const bool isInFront = GetDepthBehindSurface(position) <= 0.0f;
        if (wasInFront && !isInFront)
        {
            // 区間を半分ずつに縮め、奥へ移った位置を求める
            float low = previousT;
            float high = t;
            [unroll]
            for (uint refine = 0; refine < 5; ++refine)
            {
                const float middle = (low + high) * 0.5f;
                if (GetDepthBehindSurface(start + delta * middle) > 0.0f)
                    high = middle;
                else
                    low = middle;
            }

            // 面に当たったなら差はほぼ 0 になる。大きく離れていれば、手前の物の後ろへ回り込んだだけなので先へ進む
            const float3 found = start + delta * high;
            if (GetDepthBehindSurface(found) < GetViewDepth(found.z) * 0.02f)
            {
                result.hit = true;
                result.uv = found.xy;
                return result;
            }
        }
        previousT = t;
        wasInFront = isInFront;
    }
    return result;
}

// 今の画面の位置に見えている点の、前フレームの色を読む。a は読めたとき 1
float4 SamplePreviousColor(float2 uv, out float2 previousUV)
{
    previousUV = uv + MotionVector.SampleLevel(ClampPointSampler, uv, 0).xy;
    if (any(previousUV < 0.0f) || any(previousUV > 1.0f))
        return 0.0f;

    // 1 画素の異常値がフレームをまたいで広がらないようにする
    float3 color = PreviousSceneColor.SampleLevel(ClampLinearSampler, previousUV, 0).rgb;
    color = select(isfinite(color), clamp(color, 0.0f, 64.0f), 0.0f);
    return float4(color, 1.0f);
}

#endif // _HESTIA_SCREEN_TRACE_HLSL_
