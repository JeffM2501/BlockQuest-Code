#version 430 core
// Voxel chunk fragment shader.
uniform sampler2D u_atlas;

struct Material
{
    vec4 color;
    vec4 params;
};

struct PointLight
{
    vec4 posRadius;
    vec4 colorIntensity;
};

layout(std430, binding = 1) readonly buffer MaterialsBuf { Material g_materials[]; };
layout(std430, binding = 2) readonly buffer LightsBuf    { PointLight g_lights[]; };
layout(std430, binding = 3) readonly buffer LookupBuf    { vec4 g_lookup[]; };

uniform vec4 u_sunDir;
uniform vec4 u_sunColor;
uniform vec4 u_skyAmbient;
uniform vec4 u_groundAmbient;
uniform vec4 u_fogColor;
uniform vec4 u_camPos;
uniform vec4 u_misc;
uniform vec4 u_highlightCell;
uniform vec4 u_highlightColor;
uniform vec4 u_caveLight;

in vec3 v_world;
in vec3 v_normal;
in float v_ao;
in float v_sky;
flat in uint v_material;
flat in uint v_normalIdx;
flat in uint v_topCross;
in vec2 v_spriteUV;
flat in float v_waterTop;

out vec4 fragColor;

uint textureFace(uint normalIdx, bool cross)
{
    if (cross) return 7u;
    return normalIdx >= 6u ? 6u : normalIdx;
}

float hash13(vec3 p)
{
    p = fract(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}

float caustics(vec2 p, float t)
{
    const float TAU = 6.28318530718;
    vec2 q = mod(fract(p) * TAU, TAU) - 250.0;
    vec2 it = q;
    float c = 1.0;
    const float inten = 0.005;
    for (int n = 0; n < 4; ++n)
    {
        float tt = t * (1.0 - 3.5 / float(n + 1));
        it = q + vec2(cos(tt - it.x) + sin(tt + it.y), sin(tt - it.y) + cos(tt + it.x));
        c += 1.0 / length(vec2(q.x / (sin(it.x + tt) / inten), q.y / (cos(it.y + tt) / inten)));
    }
    c /= 4.0;
    c = 1.17 - pow(abs(c), 1.4);
    return pow(abs(c), 8.0);
}

void main()
{
    Material mat = g_materials[v_material];
    vec3 n = normalize(v_normal);

    vec3 voxel = floor(v_world - n * 0.01);
    float h = hash13(voxel + float(v_material) * 0.173);
    vec3 albedo = mat.color.rgb * (1.0 + (h - 0.5) * 2.0 * mat.params.x);

    bool isCross = (v_topCross >> 3) != 0u;
    if (isCross && u_misc.w > 0.0)
    {
        float camDist = length(v_world - u_camPos.xyz);
        uvec2 px = uvec2(gl_FragCoord.xy) & 3u;
        const float bayer[16] = float[16](0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0, 7.0, 13.0, 5.0);
        if (clamp((camDist - u_misc.w) / u_misc.w, 0.0, 1.0) <= (bayer[px.y * 4u + px.x] + 0.5) / 16.0) discard;
    }

    uint face = textureFace(v_normalIdx, isCross);
    vec4 tile = g_lookup[v_material * 8u + face];
    uint flags = uint(tile.w);
    uint variants = ((flags >> 2) & 15u) + 1u;
    if (variants > 1u)
    {
        float hv = hash13(voxel * 1.618 + float(v_material) * 0.371 + 41.7);
        uint k = min(uint(hv * float(variants)), variants - 1u);
        if (k > 0u) tile = g_lookup[(flags >> 6) + k - 1u];
    }

    uint hq = (v_topCross & 7u) == 0u ? 4u : (v_topCross & 7u);
    float top = voxel.y + float(hq) * 0.25;
    vec3 w = v_world;
    vec2 uv;
    vec2 cont;
    if (isCross)                 { uv = v_spriteUV; cont = uv; }
    else if (v_normalIdx == 0u)  { uv = vec2(-w.z, top - w.y); cont = vec2(-w.z, -w.y); }
    else if (v_normalIdx == 1u)  { uv = vec2( w.z, top - w.y); cont = vec2( w.z, -w.y); }
    else if (v_normalIdx == 4u)  { uv = vec2( w.x, top - w.y); cont = vec2( w.x, -w.y); }
    else if (v_normalIdx == 5u)  { uv = vec2(-w.x, top - w.y); cont = vec2(-w.x, -w.y); }
    else if (v_normalIdx <= 3u)  { uv = vec2( w.x, w.z); cont = uv; }
    else if (v_normalIdx <= 7u)  { uv = vec2( w.z, w.x); cont = uv; }
    else                         { uv = vec2( w.x, w.z); cont = uv; }

    vec2 dx = dFdx(cont) * tile.z;
    vec2 dy = dFdy(cont) * tile.z;
    if (tile.w >= 1.0)
    {
        vec2 local = isCross ? clamp(uv, 0.0, 1.0) * 0.999 : fract(uv);
        vec4 tex = textureGrad(u_atlas, tile.xy + local * tile.z, dx, dy);
        bool cutout = isCross || mod(tile.w, 4.0) >= 2.0;
        if (cutout && tex.a < 0.5) discard;
        albedo = (cutout ? tex.rgb : mix(mat.color.rgb, tex.rgb, tex.a)) * (1.0 + (h - 0.5) * 0.6 * mat.params.x);
    }

    float ao = mix(0.28, 1.0, v_ao * v_ao * (3.0 - 2.0 * v_ao));
    float sky = v_sky * v_sky;

    float ndl = clamp(dot(n, u_sunDir.xyz), 0.0, 1.0);
    vec3 light = u_sunColor.rgb * (u_sunDir.w * ndl * sky);
    float up = n.y * 0.5 + 0.5;
    light += mix(u_groundAmbient.rgb, u_skyAmbient.rgb, up) * (u_misc.z + (1.0 - u_misc.z) * sky);
    light += u_caveLight.rgb * (1.0 - sky);
    light *= ao;

    float depth = v_waterTop - v_world.y;
    if (depth > 0.0 && u_sunDir.w > 0.0 && u_sunDir.y > 0.05)
    {
        vec2 slant = u_sunDir.xz / max(u_sunDir.y, 0.25) * 0.75;
        vec3 an = abs(n);
        vec2 plane = an.y >= 0.5 ? v_world.xz - slant * depth : an.x > an.z ? vec2(v_world.z, v_world.y) : vec2(v_world.x, v_world.y);
        vec2 at = plane / 5.0;
        float t = u_misc.y * 0.45;
        float raw = caustics(at, t) + caustics(at * 1.7 + 0.37, t * 1.3 + 2.0) * 0.6;
        float c = smoothstep(0.12, 0.55, raw);
        float facing = n.y > -0.5 ? 0.45 + 0.55 * clamp(dot(n, u_sunDir.xyz), 0.0, 1.0) : 0.0;
        float fade = clamp(depth * 6.0, 0.0, 1.0) * exp(-depth * 0.12);
        float k = u_sunDir.w * clamp(v_sky * 3.0, 0.0, 1.0) * facing * fade;
        light *= 1.0 - 0.3 * clamp(k, 0.0, 1.0);
        light += u_sunColor.rgb * (c * 2.4 * k) * ao;
    }

    uint count = uint(u_misc.x);
    for (uint li = 0u; li < count; ++li)
    {
        PointLight pl = g_lights[li];
        vec3 d = pl.posRadius.xyz - v_world;
        float dist = length(d);
        float r = pl.posRadius.w;
        if (dist >= r) continue;
        float ratio = dist / r;
        float window = clamp(1.0 - ratio * ratio * ratio * ratio, 0.0, 1.0);
        window *= window;
        float att = window / (dist * dist * 0.35 + 1.0);
        float lambert = clamp(dot(n, d / max(dist, 1e-3)), 0.0, 1.0) * 0.75 + 0.25;
        light += pl.colorIntensity.rgb * (pl.colorIntensity.w * att * lambert) * mix(0.55, 1.0, ao);
    }

    vec3 color = albedo * light + mat.color.rgb * mat.params.y;
    if (u_highlightCell.w > 0.5 && all(equal(floor(v_world - n * 0.02), u_highlightCell.xyz)))
    {
        float rim = 1.0 - clamp(dot(n, normalize(u_camPos.xyz - v_world)), 0.0, 1.0);
        color += u_highlightColor.rgb * (0.35 + 1.4 * rim * rim);
    }

    float camDist = length(v_world - u_camPos.xyz);
    float fog = clamp((camDist - u_fogColor.w) / max(u_camPos.w - u_fogColor.w, 1.0), 0.0, 1.0);
    color = mix(color, u_fogColor.rgb, fog * fog);

    fragColor = vec4(color, 1.0);
}
