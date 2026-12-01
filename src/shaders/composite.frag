#version 450

// Puts the overlay on an HDR10 frame (overlay.cpp's composite subpass). The
// overlay was drawn into its own sRGB image, so its edges and translucent
// panels are blended in linear light; here it goes over the game's pixels,
// also in linear light. Blending straight into the swapchain would mix PQ
// values, which are so far from linear that text's anti-aliased edges all
// but vanish.

layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput frame;
layout(input_attachment_index = 1, set = 0, binding = 1) uniform subpassInput overlay;

layout(push_constant) uniform Push {
    // Paper white / 10000 nits (PQ's 1.0).
    float hdr_scale;
} pc;

layout(location = 0) out vec4 out_color;

const float m1 = 0.1593017578125, m2 = 78.84375;
const float c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;

// SMPTE ST 2084 (PQ): linear, 1.0 = 10000 nits, to its encoding and back.
vec3 pq_encode(vec3 y) {
    vec3 p = pow(clamp(y, 0.0, 1.0), vec3(m1));
    return pow((c1 + c2 * p) / (1.0 + c3 * p), vec3(m2));
}

vec3 pq_decode(vec3 e) {
    vec3 p = pow(clamp(e, 0.0, 1.0), vec3(1.0 / m2));
    return pow(max(p - c1, 0.0) / (c2 - c3 * p), vec3(1.0 / m1));
}

// Linear BT.709 primaries to BT.2020's.
vec3 bt709_to_bt2020(vec3 c) {
    return vec3(dot(vec3(0.627404, 0.329283, 0.043313), c), dot(vec3(0.069097, 0.919540, 0.011362), c),
                dot(vec3(0.016391, 0.088013, 0.895595), c));
}

void main() {
    // Linear BT.709, premultiplied, 1.0 = paper white (read through the
    // _SRGB format, which decodes).
    vec4 o = subpassLoad(overlay);
    if (o.a <= 0.0) discard;  // the game's pixel as it is
    vec4 f = subpassLoad(frame);
    vec3 ui = bt709_to_bt2020(o.rgb) * pc.hdr_scale;
    out_color = vec4(pq_encode(ui + pq_decode(f.rgb) * (1.0 - o.a)), f.a);
}
