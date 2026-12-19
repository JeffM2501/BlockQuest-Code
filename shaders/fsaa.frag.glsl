#version 430 core
// Post-grade screen-space anti-aliasing (FXAA-style edge smoothing).
uniform sampler2D u_graded;
uniform vec4 u_texelSize; // xy = 1 / size, zw = size

in vec2 v_uv;
out vec4 fragColor;

float luma(vec3 c)
{
    return dot(c, vec3(0.299, 0.587, 0.114));
}

void main()
{
    vec2 inv = u_texelSize.xy;
    vec3 rgbM  = texture(u_graded, v_uv).rgb;
    vec3 rgbNW = textureOffset(u_graded, v_uv, ivec2(-1,  1)).rgb;
    vec3 rgbNE = textureOffset(u_graded, v_uv, ivec2( 1,  1)).rgb;
    vec3 rgbSW = textureOffset(u_graded, v_uv, ivec2(-1, -1)).rgb;
    vec3 rgbSE = textureOffset(u_graded, v_uv, ivec2( 1, -1)).rgb;

    float lumaM  = luma(rgbM);
    float lumaNW = luma(rgbNW);
    float lumaNE = luma(rgbNE);
    float lumaSW = luma(rgbSW);
    float lumaSE = luma(rgbSE);

    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
    float range = lumaMax - lumaMin;

    // Early out on flat regions so textures and details stay sharp.
    if (range < max(0.0312, lumaMax * 0.125))
    {
        fragColor = vec4(rgbM, 1.0);
        return;
    }

    vec2 dir;
    dir.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));
    dir.y =  ((lumaNW + lumaSW) - (lumaNE + lumaSE));

    float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * (0.25 * (1.0 / 8.0)), 1.0 / 128.0);
    float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    dir = clamp(dir * rcpDirMin, vec2(-8.0), vec2(8.0)) * inv;

    vec3 rgbA = 0.5 * (
        texture(u_graded, v_uv + dir * (1.0 / 3.0 - 0.5)).rgb +
        texture(u_graded, v_uv + dir * (2.0 / 3.0 - 0.5)).rgb);
    vec3 rgbB = rgbA * 0.5 + 0.25 * (
        texture(u_graded, v_uv + dir * -0.5).rgb +
        texture(u_graded, v_uv + dir *  0.5).rgb);

    float lumaB = luma(rgbB);
    fragColor = vec4((lumaB < lumaMin || lumaB > lumaMax) ? rgbA : rgbB, 1.0);
}
