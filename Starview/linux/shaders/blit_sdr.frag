#version 450
// SDR presentation: 8-bit texture already holds sRGB-encoded values and the
// SDR swapchain expects sRGB encoding, so this is a straight pass-through.
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 oColor;
layout(set = 2, binding = 0) uniform sampler2D uTex;
void main() {
    vec4 c = texture(uTex, vUV);
    oColor = vec4(c.rgb, 1.0);
}
