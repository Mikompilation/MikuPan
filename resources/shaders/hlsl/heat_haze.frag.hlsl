#include "mikupan_common.hlsli"

struct PSInput
{
    float4 position : SV_Position;
    float4 vUVData : TEXCOORD0;
    float4 uColor : TEXCOORD1;
};

float3 SampleGhostField(float2 uv)
{
    // The source is a 640 x 224 field in a 1024 x 256 texture. Filter in
    // field units so higher render resolutions do not sharpen the warp.
    float2 stepUV = uFramebufferUvScale.xy / float2(1024.0, 256.0);
    float3 sum = 4.0 * uTexture.Sample(uTextureSampler, saturate(uv)).rgb;
    sum += uTexture.Sample(uTextureSampler, saturate(uv + stepUV)).rgb;
    sum += uTexture.Sample(uTextureSampler, saturate(uv - stepUV)).rgb;
    sum += uTexture.Sample(uTextureSampler, saturate(uv + float2(stepUV.x, -stepUV.y))).rgb;
    sum += uTexture.Sample(uTextureSampler, saturate(uv - float2(stepUV.x, -stepUV.y))).rgb;
    return sum * 0.125;
}

float4 ResolveGhost(PSInput input, float mask)
{
    float3 field = SampleGhostField(input.vUVData.xy);
    if (uFlags2.w == 7)
        return float4(field, mask);

    // Approximate repeated MODULATE + additive feedback on the live sheet.
    // This is a bounded PC transfer curve, independent of the frame rate.
    // The original fans are still drawn once after the scene effects.
    float3 spread = input.vUVData.zzw;
    float3 overlap = lerp(spread, input.uColor.rgb, 0.75);
    float3 gain = pow(1.0 + saturate(overlap), 8.0);
    float3 exposed = saturate(field * gain);
    float2 uv = saturate(input.position.xy / uRenderSize.xy);
    float3 scene = uTexture.Sample(uTextureSampler, uv).rgb;
    return float4(lerp(scene, exposed, mask), 1.0);
}

float4 main(PSInput input) : SV_Target0
{
    float mask = saturate(input.uColor.a);
    if (mask <= (1.0 / 255.0))
    {
        discard;
    }

    if (uFlags2.w == 6 || uFlags2.w == 7)
        return ResolveGhost(input, mask);

    float2 src_uv;
    float2 dst_uv;
    bool resolve_deform = false;
    bool modulate = false;

    if (uFlags2.w == 1)
    {
        // The screen-copy is stored top-down, and SV_Position.y is already
        // top-down, so sample with position.y directly. Using 1.0 - position.y
        // mirrors it vertically and composites a flipped full-screen copy of
        // the scene (the "double flipped screen effect").
        float2 screen_uv = clamp(float2(input.position.x / uRenderSize.x,
                                        input.position.y / uRenderSize.y),
                                 0.0.xx, 1.0.xx);
        src_uv = screen_uv;
        dst_uv = screen_uv;
    }
    else if (uFlags2.w == 2)
    {
        // The screen-copy is stored top-down, and SV_Position.y is already
        // top-down, so sample with position.y directly. Using 1.0 - position.y
        // mirrors it vertically and composites a flipped full-screen copy of
        // the scene (the "double flipped screen effect").
        float2 screen_uv = clamp(float2(input.position.x / uRenderSize.x,
                                        input.position.y / uRenderSize.y),
                                 0.0.xx, 1.0.xx);
        src_uv = clamp(input.vUVData.xy, 0.0.xx, 1.0.xx);
        dst_uv = screen_uv;
        resolve_deform = true;
    }
    else if (uFlags2.w == 3)
    {
        src_uv = clamp(
            uFramebufferUvOffset.xy + input.vUVData.xy * uFramebufferUvScale.xy,
            uFramebufferUvOffset.xy,
            uFramebufferContentUvMax.xy);
        dst_uv = src_uv;
        modulate = true;
    }
    else if (uFlags2.w == 4)
    {
        float2 screen_uv = clamp(float2(input.position.x / uRenderSize.x,
                                        input.position.y / uRenderSize.y),
                                 0.0.xx, 1.0.xx);
        src_uv = screen_uv;
        dst_uv = screen_uv;
        modulate = true;
    }
    else if (uFlags2.w == 5)
    {
        src_uv = clamp(input.vUVData.xy, 0.0.xx, 1.0.xx);
        dst_uv = src_uv;
        modulate = true;
    }
    else
    {
        src_uv = clamp(
            uFramebufferUvOffset.xy + input.vUVData.xy * uFramebufferUvScale.xy,
            uFramebufferUvOffset.xy,
            uFramebufferContentUvMax.xy);
        dst_uv = clamp(
            uFramebufferUvOffset.xy + input.vUVData.zw * uFramebufferUvScale.xy,
            uFramebufferUvOffset.xy,
            uFramebufferContentUvMax.xy);
    }

    float3 src = uTexture.Sample(uTextureSampler, src_uv).rgb;
    float3 out_rgb;

    if (modulate)
    {
        out_rgb = src * input.uColor.rgb;
    }
    else
    {
        float3 dst = uTexture.Sample(uTextureSampler, dst_uv).rgb;
        float color_strength = max(max(input.uColor.r, input.uColor.g), input.uColor.b);
        float refract_strength = clamp(color_strength, 0.0, 1.0);
        float3 refracted = lerp(dst, src, refract_strength);
        out_rgb = resolve_deform ? lerp(dst, refracted, mask) : refracted;
    }

    if (uFlags2.x != 0)
    {
        out_rgb = ToBlackWhite(out_rgb);
    }

    return float4(out_rgb, resolve_deform ? 1.0 : mask);
}
