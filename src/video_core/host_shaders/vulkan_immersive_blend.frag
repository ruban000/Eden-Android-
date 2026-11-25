// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#version 460 core

layout(location = 0) in vec2 frag_tex_coord;
layout(location = 0) out vec4 color;

layout(binding = 0) uniform sampler2D current_frame;
layout(binding = 1) uniform sampler2D previous_frame;

layout(push_constant) uniform PushConstants {
    float blend_factor;
} pc;

void main() {
    const float margin = -0.125;
    vec2 adjusted_coord = frag_tex_coord * (1.0 - 2.0 * margin) + margin;
    vec4 current_color = texture(current_frame, adjusted_coord);
    vec4 prev_color = texture(previous_frame, frag_tex_coord);
    color = mix(prev_color, current_color, pc.blend_factor);
}