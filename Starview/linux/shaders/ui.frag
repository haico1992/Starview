#version 450
// Overlay UI compositing: straight-alpha RGBA8 canvas.
// On the SDR swapchain the canvas is already sRGB-encoded (pass-through);
// on the HDR extended-linear swapchain it is linearised so UI white sits at
// SDR white level instead of blowing out.
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 oColor;
layout(set = 3, binding = 0) uniform UBO {
    vec4 params; // x: toLinear, y: PQ active (>0), z: PQ reference white nits, w: alpha multiplier
} ubo;
layout(set = 2, binding = 0) uniform sampler2D uTex;

vec3 srgbToLinear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

void main() {
    vec4 c = texture(uTex, vUV);
    vec3 rgb = ubo.params.x > 0.5 ? srgbToLinear(c.rgb) : c.rgb;
    if (ubo.params.y > 0.0) {
        // HDR10 PQ swapchain: UI white sits at SDR white; encode nits as PQ
        // with BT.2020 primaries.
        const mat3 M = mat3(
             0.6274,  0.0691,  0.0164,
             0.3293,  0.9195,  0.0880,
             0.0433,  0.0114,  0.8956);
        // Reference white of the PQ surface (uniform: 203 default or 1000).
        vec3 nits = M * (rgb * ubo.params.z);
        const float m1 = 0.1593017578125;
        const float m2 = 78.84375;
        const float c1 = 0.8359375;
        const float c2 = 18.8515625;
        const float c3 = 18.6875;
        vec3 y = pow(max(nits / 10000.0, vec3(0.0)), vec3(m1));
        rgb = pow((c1 + c2 * y) / (1.0 + c3 * y), vec3(m2));
    }
    oColor = vec4(rgb, c.a * ubo.params.w);
}
