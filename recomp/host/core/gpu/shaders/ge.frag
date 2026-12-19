// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo, profiles/mhp3rd/host/gpu/shaders/ge.frag (commit b61852a); licenses/Yakumo-MIT.txt.
#version 450

layout(location = 0) in vec2 frag_texcoord;
layout(location = 1) in vec4 frag_color;
layout(location = 2) in vec3 frag_specular;
layout(location = 3) in float frag_fog;
layout(location = 4) flat in vec4 frag_uv_rect;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform sampler2D guest_texture;

// False for pipelines of draws without an alpha test (texture_params.w 0):
// the discard below is then compiled out, so tiled GPUs keep their early
// depth test and hidden surface removal for them.
#ifndef GE_NO_ALPHA_TEST
#ifdef GE_NO_SPECIALIZATION
// kGeFragmentShaderPlain, for GPU compatibility mode: the same shader with no
// specialization constant at all, for drivers that fail to build one. Every
// draw keeps the test, which passes where nothing is tested.
const bool kAlphaTest = true;
#else
layout(constant_id = 0) const bool kAlphaTest = true;
#endif
#endif

layout(push_constant) uniform Push {
    mat4 transform;
    vec4 viewport;
    vec4 texture_params; // x: texture enabled, y: texture function, z: alpha ref, w: alpha func
    vec4 uv_transform;
    vec4 view_z;
} push;

// Only the fog colour is read here; the block is described in ge.vert.
layout(set = 1, binding = 0) uniform Environment {
    vec4 ambient;
    vec4 fog;
    vec4 fog_color;
} lighting;

// Sharp bilinear, for the 2D interface (texture_params.x 2, issue #164): a
// texel magnified to several pixels keeps its colour across them and blends
// with its neighbour only over the last pixel at its edge, so pixel art stays
// crisp at any scale, whole or not, without the blur of plain bilinear. The
// coordinate is moved towards the nearest texel centre, and the bilinear
// sampler does the one pixel of blending that is left.
vec2 sharp_bilinear(vec2 uv) {
    vec2 size = vec2(textureSize(guest_texture, 0));
    vec2 texel = uv * size - 0.5;
    vec2 base = floor(texel);
    vec2 pixels_per_texel = max(1.0 / max(fwidth(texel), vec2(1e-6)), vec2(1.0));
    vec2 f = clamp((texel - base - 0.5) * pixels_per_texel + 0.5, 0.0, 1.0);
    // AljibaXC: magnified by a whole number (a piece drawn into an upscaled buffer, as
    // Rondo of Blood and SotN draw their picture: 1 texel to 2, 3, 4 pixels), each pixel
    // takes its own texel's centre, with no blend at all: every pixel already
    // falls inside one texel. Blending there made dark dots along the edges of
    // the pieces Dracula is drawn from in SotN's prologue on Adreno (Android). Other scales (the
    // picture stretched to the screen) keep the one blended pixel.
    vec2 whole = step(abs(pixels_per_texel - floor(pixels_per_texel + 0.5)), vec2(0.05)) *
                 step(vec2(1.5), pixels_per_texel);
    vec2 own = floor(uv * size) + 0.5;
    return mix(base + f + 0.5, own, whole) / size;
}

void main() {
    vec4 color = frag_color;
    if (push.texture_params.x > 0.5) {
        bool sharp = push.texture_params.x > 1.5;
        vec2 uv = sharp ? sharp_bilinear(frag_texcoord) : frag_texcoord;
        // AljibaXC: a nudge of a quarter of a pixel's step through the texture.
        // Upscaled, a pixel's centre can fall exactly on a texel border (2x:
        // Symphony of the Night's health bars, Dracula's cape). Adreno places
        // vertices on a coarser grid (about 1/16 pixel) than desktop GPUs, which
        // shifts the texture by a fraction of a pixel's step: some rows then took
        // the neighbouring texel (black or transparent dots). Exactly on the
        // border the GE takes the texel to the right/below, as now every GPU. A
        // pixel's centre is half a pixel from any shape's edge, so a quarter step
        // never leaves the shape (a fixed 1/256 texel did, where a texel spans
        // many pixels: lines along the cape's edges; 1/16 step was too little).
        // 2D (through-mode) draws only: 3D models' filtered textures stay put.
        // Android only (viewport.w bit 8): on desktop GPUs the quarter step gave
        // Rondo of Blood's and SotN's sprites dark outlines (texels next to them).
        // Not with sharp bilinear (Rondo of Blood and SotN draw everything so): it blends
        // smoothly, so a border cannot pick a wrong texel, and the step measured on
        // its output (flat inside a texel, steep at its edge) reached the texels
        // past a sprite's edge on Adreno: dark dots along Dracula's cape and the
        // floor in SotN's prologue. The step comes from the interpolated coordinate.
        if (!sharp && push.viewport.z > 0.5 && (int(push.viewport.w + 0.5) & 8) != 0) {
            vec2 size = vec2(textureSize(guest_texture, 0));
            uv += 0.25 * fwidth(frag_texcoord * size) / size;
        }
        // AljibaXC: transformed draws whose u (viewport.w bit 16) or v (bit 32) clamps at
        // the texture's edge: no further than its edge texels' centres (the sampler repeats).
        int edge_clamp = int(push.viewport.w + 0.5) & 48;
        if (push.viewport.z < 0.5 && edge_clamp != 0) {
            vec2 half_texel = 0.5 / vec2(textureSize(guest_texture, 0));
            vec2 clamped = clamp(uv, half_texel, 1.0 - half_texel);
            if ((edge_clamp & 16) != 0) uv.x = clamped.x;
            if ((edge_clamp & 32) != 0) uv.y = clamped.y;
        }
        vec4 texel = texture(guest_texture, clamp(uv, frag_uv_rect.xy, frag_uv_rect.zw));
        int function = int(push.texture_params.y + 0.5);
        // AljibaXC: +8 = the GE's TCC "RGB": the texture's alpha is not used, the
        // vertex alpha alone is (Yakumo always used the texture's alpha; DXC's
        // stage-title ripple samples a framebuffer copy whose alpha - the
        // stencil - is 0, which made every strip transparent).
        // AljibaXC: +16 = an uploaded texture, stored with premultiplied alpha (see
        // upload_texture): divide it back out where alpha comes from the texture.
        // AljibaXC: +32 = the GE's colour doubling: the result's colour x 2 (the PC
        // Engine emulator draws its picture at half brightness and doubles it).
        bool doubled = function >= 32;
        if (doubled) function -= 32;
        bool premultiplied = function >= 16;
        if (premultiplied) function -= 16;
        bool rgb_only = function >= 8;
        if (premultiplied && !rgb_only && texel.a > 0.0) texel.rgb = min(texel.rgb / texel.a, vec3(1.0));
        if (rgb_only) { function -= 8; texel.a = 1.0; }
        if (function == 4) {          // AljibaXC: add (Yakumo treated it as replace)
            color = vec4(min(color.rgb + texel.rgb, vec3(1.0)), color.a * texel.a);
        } else if (rgb_only && function >= 3) {   // replace: colour from the texture, alpha from the vertex
            color = vec4(texel.rgb, color.a);
        } else if (function == 0) {   // modulate
            color *= texel;
        } else if (function == 1) {   // decal
            color = vec4(mix(color.rgb, texel.rgb, texel.a), color.a);
        } else if (function == 2) {   // blend
            color = vec4(mix(color.rgb, texel.rgb, texel.rgb), color.a * texel.a);
        } else {                      // replace and everything else
            color = texel;
        }
        if (doubled) color.rgb = min(color.rgb * 2.0, vec3(1.0));
    }

    // A separate specular term is added after texturing, then fog blends
    // towards its colour; neither touches alpha.
    color.rgb = min(color.rgb + frag_specular, vec3(1.0));
    if ((int(push.viewport.w + 0.5) & 1) != 0) color.rgb = mix(lighting.fog_color.rgb, color.rgb, clamp(frag_fog, 0.0, 1.0));

    // The alpha-free plain variant has neither specialization constants nor
    // a discard instruction. Select it only when the pipeline needs no test.
#ifndef GE_NO_ALPHA_TEST
    // PSP alpha test, evaluated per fragment.
    if (!kAlphaTest) {
        out_color = color;
        return;
    }
    // AljibaXC: the GE's colour test (viewport.w bit 4; view_z: masked reference,
    // mask, function): the fragment's 8-bit RGB, masked, against the reference.
    if ((int(push.viewport.w + 0.5) & 4) != 0) {
        uvec3 c8 = uvec3(clamp(color.rgb, 0.0, 1.0) * 255.0 + 0.5);
        uint rgb = c8.r | (c8.g << 8) | (c8.b << 16);
        uint mask = uint(push.view_z.y);   // exact: 24-bit integers (+0.5 would round 0xFFFFFF up to 2^24)
        uint ref = uint(push.view_z.x);
        int ct = int(push.view_z.z + 0.5);
        bool equal = (rgb & mask) == ref;
        if (ct == 0 || (ct == 2 && !equal) || (ct == 3 && equal)) discard;
    }
    int alpha_function = int(push.texture_params.w + 0.5);
    float reference = push.texture_params.z / 255.0;
    float alpha = color.a;
    bool passed = true;
    if (alpha_function == 1) passed = false;                     // never
    else if (alpha_function == 2) passed = abs(alpha - reference) < 0.002;
    else if (alpha_function == 3) passed = abs(alpha - reference) >= 0.002;
    else if (alpha_function == 4) passed = alpha < reference;
    else if (alpha_function == 5) passed = alpha <= reference;
    else if (alpha_function == 6) passed = alpha > reference;
    else if (alpha_function == 7) passed = alpha >= reference;
    if (!passed) discard;
#endif

    out_color = color;
}
