// SPDX-License-Identifier: GPL-2.0-or-later
// GPU rasteriser: positions arrive in clip space (W = 1/(1/w) for 3D, 1 for 2D),
// so the GPU interpolates colour and texture coordinates perspective-correctly.
#version 450
layout(location = 0) in vec4 in_pos;
layout(location = 1) in vec4 in_col;      // 0..1
layout(location = 2) in vec2 in_uv;       // normalised
layout(location = 0) out vec4 v_col;
layout(location = 1) out vec2 v_uv;
void main() { gl_Position = in_pos; v_col = in_col; v_uv = in_uv; }
