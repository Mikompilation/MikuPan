#version 330 core

in vec4 vUVData;
in vec4 uColor;

out vec4 FragColor;

uniform sampler2D uTexture;
uniform vec2 uFramebufferUvOffset;
uniform vec2 uFramebufferUvScale;
uniform vec2 uFramebufferContentUvMax;
uniform int uUseScreenPos;
uniform vec2 uRenderSize;
uniform int uBlackWhiteMode;
uniform vec2 uDeformHalfExtent;

vec3 ToBlackWhite(vec3 color)
{
    float gray = (color.r + color.g + color.b) / 3.0;
    return vec3(gray);
}

void main()
{
    float mask = clamp(uColor.a, 0.0, 1.0);

    if (mask <= (1.0 / 255.0))
    {
        discard;
    }

    vec2 src_uv;
    vec2 dst_uv;
    bool resolve_deform = false;
    bool modulate = false;

    if (uUseScreenPos == 1)
    {
        // gl_FragCoord origin is bottom-left; the screen copy blit flips Y, so invert Y.
        // The render buffer has the full 3D scene across its entire extent (no letterbox),
        // so clamp to [0,1] — not to the PS2 content region.
        vec2 screen_uv = clamp(vec2(gl_FragCoord.x / uRenderSize.x,
                                    1.0 - gl_FragCoord.y / uRenderSize.y),
                               vec2(0.0), vec2(1.0));
        src_uv = screen_uv;
        dst_uv = screen_uv;
    }
    else if (uUseScreenPos == 2)
    {
        vec2 screen_uv = clamp(vec2(gl_FragCoord.x / uRenderSize.x,
                                    1.0 - gl_FragCoord.y / uRenderSize.y),
                               vec2(0.0), vec2(1.0));
        src_uv = clamp(vUVData.xy, vec2(0.0), vec2(1.0));
        dst_uv = screen_uv;
        resolve_deform = true;
    }
    else if (uUseScreenPos == 3)
    {
        src_uv = clamp(uFramebufferUvOffset + vUVData.xy * uFramebufferUvScale,
                       uFramebufferUvOffset, uFramebufferContentUvMax);
        dst_uv = src_uv;
        modulate = true;
    }
    else if (uUseScreenPos == 4)
    {
        vec2 screen_uv = clamp(vec2(gl_FragCoord.x / uRenderSize.x,
                                    1.0 - gl_FragCoord.y / uRenderSize.y),
                               vec2(0.0), vec2(1.0));
        src_uv = screen_uv;
        dst_uv = screen_uv;
        modulate = true;
    }
    else if (uUseScreenPos == 5)
    {
        src_uv = clamp(vUVData.xy, vec2(0.0), vec2(1.0));
        dst_uv = src_uv;
        modulate = true;
    }
    else if (uUseScreenPos == 6)
    {
        vec2 screen_uv = clamp(vec2(gl_FragCoord.x / uRenderSize.x,
                                    1.0 - gl_FragCoord.y / uRenderSize.y),
                               vec2(0.0), vec2(1.0));
        vec2 ps2_src = vec2(vUVData.x * 1024.0, vUVData.y * 256.0);
        src_uv = clamp(vec2((ps2_src.x - (320.0 - uDeformHalfExtent.x)) /
                            (uDeformHalfExtent.x * 2.0),
                            ps2_src.y / 224.0),
                       vec2(0.0), vec2(1.0));
        dst_uv = screen_uv;
        resolve_deform = true;
    }
    else
    {
        src_uv = clamp(
            uFramebufferUvOffset + vUVData.xy * uFramebufferUvScale,
            uFramebufferUvOffset,
            uFramebufferContentUvMax);
        dst_uv = clamp(
            uFramebufferUvOffset + vUVData.zw * uFramebufferUvScale,
            uFramebufferUvOffset,
            uFramebufferContentUvMax);
    }

    vec3 src = texture(uTexture, src_uv).rgb;
    vec3 out_rgb = src * uColor.rgb;
    if (!modulate)
    {
        vec3 dst = texture(uTexture, dst_uv).rgb;
        float color_strength = max(max(uColor.r, uColor.g), uColor.b);
        vec3 refracted = mix(dst, src, clamp(color_strength, 0.0, 1.0));
        out_rgb = resolve_deform ? mix(dst, refracted, mask) : refracted;
    }

    if (uBlackWhiteMode != 0)
    {
        out_rgb = ToBlackWhite(out_rgb);
    }

    FragColor = vec4(out_rgb, resolve_deform ? 1.0 : mask);
}
