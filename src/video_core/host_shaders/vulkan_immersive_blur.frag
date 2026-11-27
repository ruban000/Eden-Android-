// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#version 460 core

layout(location = 0) in vec2 frag_tex_coord;
layout(location = 0) out vec4 color;

layout(binding = 0) uniform sampler2D source_texture;

layout(push_constant) uniform PushConstants {
    vec2 direction;
} pc;

// Gaussian weights (mask size 5); brighter than LibretroDroid 0.5 default for stronger bar color.
const float KERNEL[5] = float[](0.0744951, 0.3339283, 0.5503939, 0.3339283, 0.0744951);

void main() {
    vec4 result = vec4(0.0);
    for (int i = -2; i <= 2; ++i) {
        result += texture(source_texture, frag_tex_coord + pc.direction * float(i)) * KERNEL[i + 2];
    }
    color = result;
}