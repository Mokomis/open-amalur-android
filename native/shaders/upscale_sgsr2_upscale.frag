#version 450

// Qualcomm SGSR v2 Upscale pass: jitter-compensated spatial reconstruction + YCoCg temporal accumulation.
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outHistory;

layout(set = 0, binding = 0) uniform sampler2D colorTex;
layout(set = 0, binding = 1) uniform sampler2D motionDepthTex;
layout(set = 0, binding = 2) uniform sampler2D prevHistoryTex;

layout(push_constant) uniform Sgsr2UpscaleParams {
    vec2 srcOrigin;
    vec2 srcSpan;
    vec2 renderSize;
    vec2 texInvSize;
    vec2 displaySize;
    vec2 jitterOffset;
    float resetHistory;
    float sharpness;
    vec2 pad;
} params;

vec3 rgbToYCoCg(vec3 c)
{
    return vec3(
         0.25 * c.r + 0.5 * c.g + 0.25 * c.b,
         0.5  * c.r             - 0.5  * c.b,
        -0.25 * c.r + 0.5 * c.g - 0.25 * c.b
    );
}

vec3 yCoCgToRgb(vec3 ycc)
{
    float t = ycc.x - ycc.z;
    return vec3(t + ycc.y, ycc.x + ycc.z, t - ycc.y);
}

vec3 clipToBox(vec3 p, vec3 boxCenter, vec3 boxHalf)
{
    vec3 delta = p - boxCenter;
    vec3 scale = abs(delta) / max(boxHalf, vec3(1e-5));
    float maxScale = max(scale.x, max(scale.y, scale.z));
    return maxScale > 1.0 ? boxCenter + delta / maxScale : p;
}

vec3 sampleHistoryBicubic(vec2 histUV)
{
    vec2 texSize = params.displaySize;
    vec2 invSize = 1.0 / texSize;
    vec2 samplePos = histUV * texSize;
    vec2 tc1 = floor(samplePos - 0.5) + 0.5;
    vec2 f = samplePos - tc1;
    vec2 f2 = f * f;
    vec2 f3 = f2 * f;

    vec2 w0 = f2 - 0.5 * (f3 + f);
    vec2 w1 = 1.5 * f3 - 2.5 * f2 + 1.0;
    vec2 w3 = 0.5 * (f3 - f2);
    vec2 w2 = 1.0 - w0 - w1 - w3;

    vec2 w12 = w1 + w2;
    vec2 tc0 = (tc1 - 1.0) * invSize;
    vec2 tc3 = (tc1 + 2.0) * invSize;
    vec2 tc12 = (tc1 + w2 / max(w12, vec2(1e-5))) * invSize;

    vec2 minH = 0.5 * invSize;
    vec2 maxH = 1.0 - 0.5 * invSize;

    vec3 res = vec3(0.0);
    res += textureLod(prevHistoryTex, clamp(vec2(tc12.x, tc0.y), minH, maxH), 0.0).rgb * (w12.x * w0.y);
    res += textureLod(prevHistoryTex, clamp(vec2(tc0.x, tc12.y), minH, maxH), 0.0).rgb * (w0.x * w12.y);
    res += textureLod(prevHistoryTex, clamp(vec2(tc12.x, tc12.y), minH, maxH), 0.0).rgb * (w12.x * w12.y);
    res += textureLod(prevHistoryTex, clamp(vec2(tc3.x, tc12.y), minH, maxH), 0.0).rgb * (w3.x * w12.y);
    res += textureLod(prevHistoryTex, clamp(vec2(tc12.x, tc3.y), minH, maxH), 0.0).rgb * (w12.x * w3.y);
    float wSum = (w12.x * w0.y) + (w0.x * w12.y) + (w12.x * w12.y) + (w3.x * w12.y) + (w12.x * w3.y);
    return max(res / max(wSum, 1e-5), vec3(0.0));
}

float fastLanczos2(float x)
{
    float wA = x - 4.0;
    float wB = x * wA - wA;
    wA *= wA;
    return wB * wA;
}

float sgsrWeight(vec2 delta, vec2 dir, float stdVal, float tapY, float baseY)
{
    float x = dot(delta, dir);
    float y = dot(delta, vec2(-dir.y, dir.x));
    float aX = 1.0 + clamp(stdVal * 0.5, 0.0, 1.0);
    float aY = 1.0 / aX;
    float d2 = clamp((x * x) * aY + (y * y) * aX, 0.0, 4.0);
    float w = fastLanczos2(d2);
    float diff = abs(tapY - baseY);
    return w / (1.0 + diff * diff * 8.0);
}

vec3 sgsrSpatialUpsample(vec2 texUV, vec2 minUV, vec2 maxUV)
{
    vec2 srcSize = 1.0 / params.texInvSize;
    vec4 base = textureLod(colorTex, texUV, 0.0);
    vec2 pos = texUV * srcSize - 0.5;
    vec2 baseIdx = floor(pos);
    vec2 f = pos - baseIdx;

    vec2 tlUV = clamp((baseIdx + vec2(0.0, 0.0)) * params.texInvSize, minUV, maxUV);
    vec2 trUV = clamp((baseIdx + vec2(2.0, 0.0)) * params.texInvSize, minUV, maxUV);
    vec2 blUV = clamp((baseIdx + vec2(0.0, 2.0)) * params.texInvSize, minUV, maxUV);
    vec2 brUV = clamp((baseIdx + vec2(2.0, 2.0)) * params.texInvSize, minUV, maxUV);

    vec4 tl = textureGather(colorTex, tlUV, 1);
    vec4 tr = textureGather(colorTex, trUV, 1);
    vec4 bl = textureGather(colorTex, blUV, 1);
    vec4 br = textureGather(colorTex, brUV, 1);

    float y00 = tl.y, y10 = tr.x, y01 = bl.z, y11 = br.w;
    float ym10 = tl.x, y0m1 = tl.z, y1m1 = tr.w, y20 = tr.y;
    float ym11 = bl.w, y02 = bl.x, y12 = br.x, y21 = br.y;

    float leftEdge   = abs(y10 - ym10) + abs(y11 - ym11);
    float rightEdge  = abs(y20 - y00)  + abs(y21 - y01);
    float topEdge    = abs(y01 - y0m1) + abs(y11 - y1m1);
    float bottomEdge = abs(y02 - y00)  + abs(y12 - y10);

    vec2 grad = vec2((y10 - y00) + (y11 - y01), (y01 - y00) + (y11 - y10));
    float gradLen = length(grad);
    vec2 dir = gradLen > 1e-4 ? vec2(-grad.y, grad.x) / gradLen : vec2(1.0, 0.0);

    float stdVal = clamp((leftEdge + rightEdge + topEdge + bottomEdge) * (0.5 + 0.5 * 1.5), 0.0, 2.0);
    float baseY = mix(mix(y00, y10, f.x), mix(y01, y11, f.x), f.y);

    float sumY = 0.0;
    float sumW = 0.0;
#define SGSR_ACC(ox, oy, ty)                                               \
    do {                                                                   \
        float w = sgsrWeight(vec2(float(ox), float(oy)) - f, dir, stdVal,  \
                             (ty), baseY);                                 \
        sumY += w * (ty);                                                  \
        sumW += w;                                                         \
    } while (false)
    SGSR_ACC( 0, -1, y0m1);
    SGSR_ACC( 1, -1, y1m1);
    SGSR_ACC(-1,  0, ym10);
    SGSR_ACC( 0,  0, y00);
    SGSR_ACC( 1,  0, y10);
    SGSR_ACC( 2,  0, y20);
    SGSR_ACC(-1,  1, ym11);
    SGSR_ACC( 0,  1, y01);
    SGSR_ACC( 1,  1, y11);
    SGSR_ACC( 2,  1, y21);
    SGSR_ACC( 0,  2, y02);
    SGSR_ACC( 1,  2, y12);
#undef SGSR_ACC

    float reconY = sumW > 1e-5 ? (sumY / sumW) : baseY;
    float deltaY = (reconY - base.g) * (0.65 + 0.7 * 0.5);

    vec2 cUV = clamp((baseIdx + 1.0) * params.texInvSize, minUV, maxUV);
    vec4 r4 = textureGather(colorTex, cUV, 0);
    vec4 g4 = textureGather(colorTex, cUV, 1);
    vec4 b4 = textureGather(colorTex, cUV, 2);
    vec3 minRGB = vec3(
        min(min(r4.x, r4.y), min(r4.z, r4.w)),
        min(min(g4.x, g4.y), min(g4.z, g4.w)),
        min(min(b4.x, b4.y), min(b4.z, b4.w))
    );
    vec3 maxRGB = vec3(
        max(max(r4.x, r4.y), max(r4.z, r4.w)),
        max(max(g4.x, g4.y), max(g4.z, g4.w)),
        max(max(b4.x, b4.y), max(b4.z, b4.w))
    );
    return clamp(base.rgb + vec3(deltaY), minRGB, maxRGB);
}

void main()
{
    vec2 minUV = params.srcOrigin + 0.5 * params.texInvSize;
    vec2 maxUV = params.srcOrigin + params.srcSpan - 0.5 * params.texInvSize;

    vec2 renderPos = uv * params.renderSize + params.jitterOffset;
    vec2 baseIdx = floor(renderPos) + 0.5;

    vec3 sumRGB = vec3(0.0);
    float sumW = 0.0;
    vec3 crossMean = vec3(0.0);
    vec3 m1 = vec3(0.0);
    vec3 m2 = vec3(0.0);
    vec3 minRGB = vec3(1e9);
    vec3 maxRGB = vec3(-1e9);

    for (int oy = -1; oy <= 1; ++oy) {
        for (int ox = -1; ox <= 1; ++ox) {
            vec2 center = baseIdx + vec2(float(ox), float(oy));
            vec2 sampleUV = clamp(params.srcOrigin + center * params.texInvSize, minUV, maxUV);
            vec3 tap = textureLod(colorTex, sampleUV, 0.0).rgb;

            vec2 delta = center - renderPos;
            float w = exp(-4.5 * dot(delta, delta));
            sumRGB += tap * w;
            sumW += w;

            if (abs(ox) + abs(oy) <= 1)
                crossMean += tap * 0.2;
            minRGB = min(minRGB, tap);
            maxRGB = max(maxRGB, tap);

            vec3 ycc = rgbToYCoCg(tap);
            m1 += ycc * (1.0 / 9.0);
            m2 += (ycc * ycc) * (1.0 / 9.0);
        }
    }

    vec3 upsampled = sumRGB / max(sumW, 1e-5);
    vec2 sgsrTexUV = clamp(params.srcOrigin + renderPos * params.texInvSize, minUV, maxUV);
    vec3 upsampledSgsr1 = sgsrSpatialUpsample(sgsrTexUV, minUV, maxUV);
    vec4 md = textureLod(motionDepthTex, clamp(uv, vec2(0.0), vec2(1.0)), 0.0);
    vec2 motion = md.xy;
    float disocc = md.w;
    vec2 prevUV = uv + motion;

    if (params.resetHistory > 0.5 || disocc > 0.5 ||
        prevUV.x < 0.0 || prevUV.x > 1.0 || prevUV.y < 0.0 || prevUV.y > 1.0) {
        outColor = vec4(upsampledSgsr1, 1.0);
        outHistory = vec4(upsampledSgsr1, 0.0);
        return;
    }

    vec3 prevRGB = sampleHistoryBicubic(prevUV);
    float prevConf = textureLod(prevHistoryTex, prevUV, 0.0).a;

    float motionLen = length(motion * params.displaySize);
    float motionFactor = clamp(motionLen / 16.0, 0.0, 1.0);

    vec3 sigma = sqrt(max(m2 - m1 * m1, vec3(0.0)));
    float gamma = mix(1.15, 0.65, motionFactor);
    vec3 prevYcc = rgbToYCoCg(prevRGB);
    vec3 clippedYcc = clipToBox(prevYcc, m1, gamma * sigma);
    vec3 clippedPrev = clamp(yCoCgToRgb(clippedYcc), vec3(0.0), vec3(1.0));

    // Reactive rejection only for residual mismatches or newly disoccluded slivers.
    float clipDist = length(prevYcc - clippedYcc);
    float sigmaLen = max(length(sigma), 0.03);
    float reject = clamp((clipDist - 0.25 * sigmaLen) / (1.5 * sigmaLen), 0.0, 1.0);

    vec3 curSample = mix(upsampled, upsampledSgsr1, clamp(motionFactor * 0.45 + reject, 0.0, 1.0));

    float alpha = mix(0.10, 0.35, motionFactor);
    alpha = max(alpha, mix(alpha, 0.85, reject));
    if (prevConf < 0.5)
        alpha = max(alpha, 0.35);

    vec3 accum = mix(clippedPrev, curSample, alpha);
    float newAlpha = mix(min(prevConf + 0.25, 1.0), 0.25, reject);
    float sharpScale = mix(1.0, 0.30, reject);

    vec3 span = maxRGB - minRGB;
    float lumaRange = dot(span, vec3(0.25, 0.5, 0.25));
    float edgeAtten = 1.0 / (1.0 + lumaRange * 3.5);
    vec3 lo = min(accum, minRGB);
    vec3 hi = max(accum, maxRGB);
    vec3 finalRGB = clamp(accum + (accum - crossMean) * (params.sharpness * sharpScale * edgeAtten), lo, hi);

    outColor = vec4(finalRGB, 1.0);
    outHistory = vec4(accum, newAlpha);
}
