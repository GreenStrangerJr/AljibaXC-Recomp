// SPDX-License-Identifier: GPL-2.0-or-later
// GPU rasteriser: the PSP's texture functions, colour doubling, alpha test and
// clear mode, in the same integer (/255) arithmetic as the software renderer.
#version 450
layout(location = 0) in vec4 v_col;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o;
layout(set = 2, binding = 0) uniform sampler2D tex;
layout(set = 3, binding = 0) uniform U {
    ivec4 a;      // x texture on, y function (0 modulate 1 decal 2 blend 3 replace 4 add), z texture alpha, w doubling
    ivec4 b;      // x alpha test, y function, z reference (masked), w mask
    ivec4 c;      // x clear mode
    vec4 env;     // environment colour (0..255)
} u;
bool cmp(int f, int x, int y) {
    if (f == 0) return false; if (f == 1) return true; if (f == 2) return x == y; if (f == 3) return x != y;
    if (f == 4) return x < y; if (f == 5) return x <= y; if (f == 6) return x > y; return x >= y;
}
void main() {
    ivec4 f = ivec4(floor(v_col * 255.0 + 0.5));
    if (u.c.x != 0) { o = vec4(f) / 255.0; return; }
    int r = f.r, g = f.g, b = f.b, a = f.a;
    if (u.a.x != 0) {
        ivec4 t = ivec4(floor(texture(tex, v_uv) * 255.0 + 0.5));
        int tf = u.a.y; bool ta = u.a.z != 0;
        if (tf == 0) { r = r * t.r / 255; g = g * t.g / 255; b = b * t.b / 255; if (ta) a = a * t.a / 255; }
        else if (tf == 1) {
            if (ta) { r = (r * (255 - t.a) + t.r * t.a) / 255; g = (g * (255 - t.a) + t.g * t.a) / 255; b = (b * (255 - t.a) + t.b * t.a) / 255; }
            else { r = t.r; g = t.g; b = t.b; }
        } else if (tf == 2) {
            ivec4 e = ivec4(u.env);
            r = (r * (255 - t.r) + e.r * t.r) / 255; g = (g * (255 - t.g) + e.g * t.g) / 255; b = (b * (255 - t.b) + e.b * t.b) / 255;
            if (ta) a = a * t.a / 255;
        } else if (tf == 3) { r = t.r; g = t.g; b = t.b; if (ta) a = t.a; }
        else { r += t.r; g += t.g; b += t.b; if (ta) a = a * t.a / 255; }
        if (u.a.w != 0) { r *= 2; g *= 2; b *= 2; }
    }
    r = clamp(r, 0, 255); g = clamp(g, 0, 255); b = clamp(b, 0, 255); a = clamp(a, 0, 255);
    if (u.b.x != 0 && !cmp(u.b.y, a & u.b.w, u.b.z)) discard;
    o = vec4(r, g, b, a) / 255.0;
}
