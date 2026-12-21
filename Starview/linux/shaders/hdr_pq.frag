#version 450
// HDR presentation for PQ-encoded 16-bit frames (e.g. PQ JXL / PNG):
//   PQ EOTF -> nits -> scRGB (relative to SDR white) -> source primaries -> BT.709.
// The source-primaries -> BT.709 gamut matrix (built from the frame's colour
// metadata: cICP/ICC) is passed in the uniforms; it is identity for BT.709.
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 oColor;
layout(set = 3, binding = 0) uniform FragUBO {
    vec4 params; // x: sdrWhiteNits, y: 0, z: 0, w: PQ reference white nits (0 = linear out)
    vec4 gamut0; // source->BT.709 matrix row 0 (xyz)
    vec4 gamut1; // row 1
    vec4 gamut2; // row 2
} ubo;
layout(set = 2, binding = 0) uniform sampler2D uTex;

vec3 pq_eotf(vec3 e) {
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;
    vec3 p = pow(max(e, vec3(0.0)), vec3(1.0 / m2));
    vec3 num = max(p - c1, vec3(0.0));
    vec3 den = max(c2 - c3 * p, vec3(1e-6));
    return pow(num / den, vec3(1.0 / m1)); // 1.0 == 10000 nits
}

vec3 pqEncode(vec3 nits) {
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;
    vec3 y = pow(max(nits / 10000.0, vec3(0.0)), vec3(m1));
    return pow((c1 + c2 * y) / (1.0 + c3 * y), vec3(m2));
}


// Soft highlight limit copied from tev's ColorPass (smoothClamp):
// brightnessLimit / rolloffStops are in stops above SDR white. Instead of a
// hard clamp at the display headroom (which collapses to 1.0 at 100% panel
// brightness, where KWin reports reference white == max luminance and SDL's
// headroom is 1.0), roll highlights off smoothly and let the compositor
// tone-map the PQ signal to the panel.
vec3 applyGammaG(vec3 c, float g) { return pow(max(c, vec3(0.0)), vec3(g)); }

vec3 limitBrightness(vec3 x, float logHi, float shoulderStops) {
    float shoulderStart = logHi - shoulderStops;
    vec3 logx = log2(max(x, vec3(1e-6)));
    vec3 t = (logx - shoulderStart) / shoulderStops;
    vec3 s = exp(-t);
    vec3 compressed = exp2(logHi - shoulderStops * s);
    vec3 useCompressed = step(vec3(shoulderStart + 1e-6), logx);
    return mix(x, compressed, useCompressed);
}

vec3 smoothClamp(vec3 color) {
    const float kBrightnessLimitStops = 8.0; // tev default (slider 0..8)
    const float kRolloffStops = 2.0;         // tev default softness
    color = applyGammaG(limitBrightness(applyGammaG(color, 2.2), kBrightnessLimitStops, kRolloffStops), 1.0 / 2.2);
    return clamp(color, vec3(0.0), vec3(64.0));
}

void main() {
    vec3 pq = texture(uTex, vUV).rgb;
    vec3 nits = pq_eotf(pq) * 10000.0;
    vec3 lin = nits / max(ubo.params.x, 1.0);
    // Gamut conversion: source primaries -> BT.709, from the frame's own
    // colour metadata (cICP / ICC). Identity when the source is BT.709 (e.g.
    // Lightroom "HDR Output" PNG: cICP primaries=1, tf=16); the historical
    // BT.2020 -> BT.709 matrix for HDR10 PQ otherwise.
    const mat3 M = mat3(ubo.gamut0.x, ubo.gamut1.x, ubo.gamut2.x,
                        ubo.gamut0.y, ubo.gamut1.y, ubo.gamut2.y,
                        ubo.gamut0.z, ubo.gamut1.z, ubo.gamut2.z);
    vec3 lin709 = M * lin;
    // lin709 is in SDR-white units; soft highlight limit like tev.
    lin709 = smoothClamp(max(lin709, vec3(0.0)));
    if (ubo.params.w > 0.0) {
        // HDR10 PQ swapchain: encode against the surface reference white (203
        // nits = wp_color_manager default; KWin rescales to the output's SDR
        // white, since SDL/Mesa never set_luminances on the surface).
        vec3 nits = lin709 * ubo.params.w; // SDR-white units -> surface nits
        oColor = vec4(clamp(pqEncode(nits), vec3(0.0), vec3(1.0)), 1.0);
    } else {
        oColor = vec4(lin709, 1.0);
    }
}
