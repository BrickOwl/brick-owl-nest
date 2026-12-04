// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

// The splash background: the brickowl.com header blue (#25C8FF), with lighter and deeper
// tints of it slowly turning, three silk-like wave ribbons drifting across it, and the odd
// glint catching the light on a crest.

#version 440

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float time;   // seconds, driven on the render thread
    float aspect; // width / height
};

float hash(float n) { return fract(sin(n) * 43758.5453123); }

// the height of wave ribbon i at x
float ribbon(int i, float x, float t)
{
    float fi = float(i);
    float dir = (i == 1) ? -1.0 : 1.0;
    return 0.10 + 0.115 * fi
        + 0.045 * sin(x * (2.0 + 0.4 * fi) + dir * t * (0.45 + 0.1 * fi) + fi * 1.7)
        + 0.018 * sin(x * (4.7 - 0.6 * fi) - dir * t * 0.7 + fi);
}

void main()
{
    float t = time;
    vec2 uv = qt_TexCoord0;
    vec2 p = vec2((uv.x - 0.5) * aspect, 0.5 - uv.y); // centred, y up

    // the swirl: turn the plane a little more near the middle, and warp it gently
    float r = length(p);
    float a = 0.35 * sin(t * 0.21) * exp(-r * 1.6) + t * 0.03;
    mat2 rot = mat2(cos(a), -sin(a), sin(a), cos(a));
    vec2 q = rot * p;
    q += 0.06 * vec2(sin(q.y * 3.1 + t * 0.37), cos(q.x * 2.7 - t * 0.31));

    // the mesh: soft blobs of colour drifting on slow Lissajous paths
    vec3 col = vec3(0.145, 0.784, 1.000);                          // #25C8FF, the header blue
    const vec3 c1 = vec3(0.071, 0.643, 0.902);                     // #12A4E6, deeper
    const vec3 c2 = vec3(0.106, 0.718, 0.957);                     // #1BB7F4
    const vec3 c3 = vec3(0.490, 0.878, 1.000);                     // #7DE0FF, lighter
    const vec3 c4 = vec3(0.329, 0.835, 1.000);                     // #54D5FF
    vec2 b1 = vec2(0.55 * aspect * sin(t * 0.13 + 1.0), -0.30 + 0.10 * cos(t * 0.17));
    vec2 b2 = vec2(0.45 * aspect * sin(t * 0.11 + 3.0), -0.05 + 0.18 * sin(t * 0.19 + 2.0));
    vec2 b3 = vec2(0.40 * aspect * cos(t * 0.09 + 0.5),  0.22 + 0.12 * sin(t * 0.15));
    vec2 b4 = vec2(-0.5 * aspect * cos(t * 0.07 + 2.2),  0.30 + 0.08 * cos(t * 0.21 + 1.0));
    col = mix(col, c1, 0.70 * exp(-dot(q - b1, q - b1) * 2.4));
    col = mix(col, c2, 0.55 * exp(-dot(q - b2, q - b2) * 3.2));
    col = mix(col, c3, 0.45 * exp(-dot(q - b3, q - b3) * 4.5));
    col = mix(col, c4, 0.50 * exp(-dot(q - b4, q - b4) * 3.0));

    // a quiet glow behind the owl
    col = mix(col, vec3(0.86, 0.97, 1.0), 0.30 * exp(-dot(p - vec2(0.0, 0.08), p - vec2(0.0, 0.08)) * 9.0));

    // the ribbons: a fine bright edge over a soft sheen, in the lower half
    float x = p.x;
    float y = uv.y; // 0 at the top
    for (int i = 0; i < 3; ++i) {
        float w = 1.0 - ribbon(i, x, t);   // in uv.y, from the top
        float d = y - w;
        float depth = 0.55 + 0.2 * float(i);
        col = mix(col, vec3(1.0), exp(-d * d * 26000.0) * 0.55 * depth);         // the edge
        col = mix(col, vec3(1.0), exp(-d * d * 500.0) * 0.08 * depth);           // the sheen
        if (d > 0.0)
            col = mix(col, col * vec3(0.86, 0.94, 1.0), 0.16);                     // the water below
    }

    // the glints: a few four-pointed sparkles on the crests, each flaring now and then
    for (int i = 0; i < 3; ++i) {
        const float cells = 7.0;
        float u = (x / aspect + 0.5) * cells;
        float cell = floor(u);
        float h = hash(cell * 13.7 + float(i) * 101.3);
        float gx = ((cell + 0.25 + 0.5 * h) / cells - 0.5) * aspect;
        float gy = 1.0 - ribbon(i, gx, t);
        vec2 d = vec2((x - gx), (y - gy));
        float flare = pow(max(0.0, sin(t * (0.9 + h) + h * 40.0)), 24.0);
        float star = exp(-abs(d.x) * 140.0) * exp(-abs(d.y) * 1100.0)
                   + exp(-abs(d.y) * 140.0) * exp(-abs(d.x) * 1100.0)
                   + exp(-dot(d, d) * 9000.0);
        col = mix(col, vec3(1.0), clamp(star * flare, 0.0, 1.0));
    }

    // a soft vignette, and a little noise so the gradients don't band
    col *= 1.0 - 0.14 * pow(length(uv - 0.5) * 1.25, 2.5);
    col += (hash(dot(uv, vec2(12.9898, 78.233)) + fract(t)) - 0.5) / 255.0;

    fragColor = vec4(col, 1.0) * qt_Opacity;
}
