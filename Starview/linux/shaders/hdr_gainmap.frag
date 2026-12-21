#version 450
// ISO 21496-1 / Ultra HDR gain-map composition (matches libultrahdr):
//   gain  = gm^(1/gamma)
//   boost = 2^((logMin*(1-gain) + logMax*gain) * weight)
//   hdr   = (sdr + offsetSdr) * boost - offsetHdr
// Output is scene-linear scRGB (1.0 = SDR white) for the extended-linear
// swapchain.
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 oColor;
layout(set = 3, binding = 0) uniform UBO {
    vec4 v0; // logMinBoost.xyz, weight
    vec4 v1; // logMaxBoost.xyz, normalize
    vec4 v2; // gammaInv.xyz, clampMin (SDR-white units)
    vec4 v3; // offsetSdr.xyz, offsetHdr.x
    vec4 v4; // offsetHdr.yz, pqWhiteNits (0 = linear out), clampMax (SDR-white units)
    vec4 v5; // x: bypassGainMap (>0.5 = plain sRGB base, A/B split), y: PQ reference white nits, z: RGB gain map (1 = 3-channel)
    // Base/layer primaries -> BT.2020 (what the HDR10 PQ swapchain declares).
    // Built from the image's own colour metadata (ICC/cICP), identity when
    // the file is already Rec.2020. Replaces the hardcoded 709->2020 matrix
    // that shifted Rec.2020-tagged bases a second time (oversaturated reds).
    vec4 gamut0; // row 0 (xyz)
    vec4 gamut1; // row 1
    vec4 gamut2; // row 2
};
layout(set = 2, binding = 0) uniform sampler2D uBase;
layout(set = 2, binding = 1) uniform sampler2D uGain;

vec3 srgbToLinear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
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

// Rec.709 (sRGB) linear -> Rec.2020 linear (what the HDR10 swapchain expects).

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

vec3 rec709To2020(vec3 c) {
    const mat3 M = mat3(
         0.6274,  0.0691,  0.0164,
         0.3293,  0.9195,  0.0880,
         0.0433,  0.0114,  0.8956);
    return M * c;
}


void main() {
    vec3 base = srgbToLinear(texture(uBase, vUV).rgb);
    // 1-channel gain map: replicate R; 3-channel colour gain map (v5.z=1): use RGB.
    vec4 gms = texture(uGain, vUV);
    vec3 gm = (v5.z > 0.5) ? gms.rgb : vec3(gms.r);
    vec3 gain = pow(gm, v2.xyz);
    vec3 logBoost = v0.xyz * (1.0 - gain) + v1.xyz * gain;
    vec3 boost = exp2(logBoost * v0.w);
    vec3 hdr = (base + v3.xyz) * boost - vec3(v3.w, v4.x, v4.y);
    // hdr is in SDR-white units (1.0 == the display's SDR reference white).
    // Soft highlight limit like tev instead of a hard clamp at the display
    // headroom: the gain map is applied at full weight (tev's default).
    // v5.x > 0.5 = A/B split "plain JPEG" side: show the untouched sRGB base
    // (no gain map, no offsets) so both halves differ only by the gain map.
    if (v5.x > 0.5) hdr = base;
    vec3 v = smoothClamp(max(hdr / v1.w, vec3(0.0)));
    // v4.z > 0 means the HDR10 (PQ) swapchain is active: encode into BT.2020
    // PQ. SDL/Mesa never call wp_color_manager.set_luminances for the surface,
    // so its reference white is the protocol default 203 nits and KWin maps
    // that onto the output's SDR white (scaling by sdrWhiteNits/203). Encode
    // against 203 nits so the compositor's rescale lands on the real SDR white
    // (same as HDRView/tev, which declare set_luminances themselves).
    if (v5.y > 0.0) {
        // Base primaries -> BT.2020 (identity for Rec.2020, 709->2020 for
        // BT.709-tagged bases). The HDR10 swapchain declares BT.2020, so this
        // is what the compositor expects. Using the image's own primaries
        // fixes Rec.2020-tagged Ultra HDR JPEGs (e.g. Lightroom exports whose
        // ICC says Rec.2020), which the old hardcoded 709->2020 matrix
        // double-widened -> oversaturated colours.
        const mat3 M = mat3(gamut0.x, gamut1.x, gamut2.x,
                            gamut0.y, gamut1.y, gamut2.y,
                            gamut0.z, gamut1.z, gamut2.z);
        vec3 nits = (M * v) * v5.y;
        oColor = vec4(clamp(pqEncode(nits), vec3(0.0), vec3(1.0)), 1.0);
    } else {
        oColor = vec4(v, 1.0);
    }
}
