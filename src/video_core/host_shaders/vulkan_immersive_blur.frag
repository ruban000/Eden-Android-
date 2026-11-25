// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#version 460 core

layout(location = 0) in vec2 frag_tex_coord;
layout(location = 0) out vec4 color;

layout(binding = 0) uniform sampler2D source_texture;

layout(push_constant) uniform PushConstants {
    vec2 direction;
} pc;

// Gaussian weights (mask size 5, brightness 0.5) — matches LibretroDroid defaults.
const float KERNEL[5] = float[](0.054488684, 0.24420135, 0.40262195, 0.24420135, 0.054488684);

void main() {
    vec4 result = vec4(0.0);
    for (int i = -2; i <= 2; ++i) {
        result += texture(source_texture, frag_tex_coord + pc.direction * float(i)) * KERNEL[i + 2];
    }
    color = result;
}