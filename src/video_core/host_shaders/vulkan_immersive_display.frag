// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#version 460 core

layout(location = 0) in vec2 frag_tex_coord;
layout(location = 0) out vec4 color;

layout(binding = 0) uniform sampler2D blurred_texture;

layout(push_constant) uniform PushConstants {
    vec4 foreground_bounds;
} pc;

void main() {
    vec2 normalized_coords =
        (frag_tex_coord - pc.foreground_bounds.xy) / abs(pc.foreground_bounds.zw - pc.foreground_bounds.xy);
    vec2 speed = abs(pc.foreground_bounds.zw - pc.foreground_bounds.xy);

    vec2 adjusted_coords = vec2(0.0);
    adjusted_coords -= speed * normalized_coords;
    adjusted_coords += (1.0 + speed) * step(vec2(0.0), normalized_coords) * normalized_coords;
    adjusted_coords -= (1.0 - speed) * step(vec2(1.0), normalized_coords) * (normalized_coords - vec2(1.0));

    color = texture(blurred_texture, adjusted_coords);
}