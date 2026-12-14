
#define TRUELY_WATER_REFLECTION 1
extern uniform float4 ReflectionParameters : register(c28);
extern uniform row_major float4x4 MirrorClip : register(c50);
extern uniform float4 MirrorDepthParameters : register(c54);
extern uniform row_major float4x4 MirrorInverse : register(c56);
extern uniform sampler2D MirrorColor : register(s6);
extern uniform sampler2D MirrorDepth : register(s9);

float2 MirrorUV(float2 ndc) {
    return ndc * float2(0.5, -0.5) + 0.5;
}

float MirrorViewDepth(float depth) {
    return MirrorDepthParameters.y / (depth - MirrorDepthParameters.x);
}

bool MirrorAboveWater(float2 ndc, float depth, float radius) {
    float4 point_ = mul(float4(ndc, depth, 1), MirrorInverse);
    float water = (radius + 0.04) * point_.w;
    return dot(point_.xyz, point_.xyz) > water * water;
}

bool TraceMirror(float3 origin, float3 ray, float radius, out float distance, out float2 hitUV) {
    float4 start = mul(float4(origin, 1), MirrorClip);
    float4 step = mul(float4(ray, 0), MirrorClip);
    float2 texel = MirrorDepthParameters.zw * 2;
    // The numerator of the projected ray's derivative is constant along the ray.
    float2 motion = abs(step.xy * start.w - start.xy * step.w) / texel;
    float span = max(motion.x, motion.y);
    float t = 0.02;
    float previous = 0;
    float lastGap = -1;
    float lastViewDepth = -1e6;
    float emptyRun = -2.0;
    distance = 0;
    hitUV = 0;
    [loop] for (int i = 0; i < 96 && t <= radius; ++i) {
        float4 clip = start + step * t;
        float2 ndc = clip.xy / max(clip.w, 0.001);
        [branch] if (clip.w < 0.001 || abs(ndc.x) > 1 || abs(ndc.y) > 1) {
            t = radius + 1;
        } else {
            float perTexel = min(clip.w * clip.w / max(span, 1e-8), 1e6);
            float pace = 1.5 * perTexel;
            float2 uv = MirrorUV(ndc);
            float depth = tex2Dlod(MirrorDepth, float4(uv, 0, 0)).r;
            float advance = clamp(emptyRun, 2.0, 4.0) * perTexel;
            bool ahead = false;
            [branch] if (depth < 0.99999) {
                float viewDepth = MirrorViewDepth(depth);
                float gap = viewDepth - clip.w;
                float slack = 0.5 + clip.w * 0.004;
                // Widen hit thickness when approaching a surface, entering from empty sky
                // (lastViewDepth == -1e6), or stepping off a closer trunk onto farther foliage.
                float thickness = (lastGap > 0 || viewDepth > lastViewDepth + slack)
                                      ? (t - previous) * abs(step.w) * 1.5 + slack
                                      : slack;
                lastViewDepth = viewDepth;
                float hitThresh = 0.05 + clip.w * 0.002;
                if (gap > hitThresh) {
                    if (step.w > 1e-5) {
                        float safeT = gap / step.w;
                        advance = min(max(pace, min(2.25 * perTexel, safeT * 0.4)), safeT);
                        ahead = true;
                        emptyRun = 0.0;
                        lastGap = gap;
                    } else {
                        lastGap = -1;
                    }
                } else [branch] if (gap > -thickness && MirrorAboveWater(ndc, depth, radius)) {
                    float low = previous;
                    float high = t;
                    [loop] for (int k = 0; k < 5; ++k) {
                        float middle = (low + high) * 0.5;
                        float4 c = start + step * middle;
                        float2 m = c.xy / max(c.w, 0.001);
                        float d = tex2Dlod(MirrorDepth, float4(MirrorUV(m), 0, 0)).r;
                        if (d < 0.99999 && c.w > MirrorViewDepth(d) - 0.05 && MirrorAboveWater(m, d, radius))
                            high = middle;
                        else
                            low = middle;
                    }
                    float4 h = start + step * high;
                    distance = high;
                    hitUV = MirrorUV(h.xy / max(h.w, 0.001));
                    t = radius + 1;
                } else {
                    lastGap = -1;
                }
            } else {
                lastViewDepth = -1e6;
                lastGap = -1;
            }
            if (distance == 0) {
                if (!ahead && step.w > 1e-5 && span < step.w * clip.w) {
                    t = radius + 1;
                } else {
                    if (!ahead)
                        emptyRun = min(emptyRun + 0.5, 4.0);
                    previous = t;
                    t += max(advance, 0.01 + t * 0.002);
                }
            }
        }
    }
    return distance > 0;
}

// Filter radiance and coverage together. A colour from below the waterline must
// never leak through a neighbouring object's silhouette, even on a partial hit.
float4 MirrorTap(float2 uv, float radius) {
    float depth = tex2Dlod(MirrorDepth, float4(uv, 0, 0)).r;
    float2 ndc = (uv - 0.5) * float2(2, -2);
    return depth < 0.99999 && MirrorAboveWater(ndc, depth, radius)
               ? float4(tex2Dlod(MirrorColor, float4(uv, 0, 0)).rgb, 1)
               : 0;
}

float4 FilterMirror(float2 uv, float radius) {
    float2 texel = MirrorDepthParameters.zw;
    float2 position = uv / texel - 0.5;
    float2 f = frac(position);
    float2 corner = (floor(position) + 0.5) * texel;
    float4 a = MirrorTap(corner, radius);
    float4 b = MirrorTap(corner + float2(texel.x, 0), radius);
    float4 c = MirrorTap(corner + float2(0, texel.y), radius);
    float4 d = MirrorTap(corner + texel, radius);
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// Alpha is the contribution of visible geometry to the final pixel. Use it to
// mask the sun glint from the sky behind reflected objects.
float4 ComposeWaterReflection(float3 color, samplerCUBE skyMap, float3x3 skyFrame, float3 normal, float3 toEye,
                              float3 bumpNormal, float radius) {
    float strength = saturate(ReflectionParameters.x);
    float3 N = normalize(normal);
    float3 V = normalize(toEye);
    float3 bumpN = normalize(bumpNormal);
    // Flatten both wave facets at the silhouette so reflected rays stay above the
    // spherical surface. Sky gets livelier ripples; traced geometry stays calmer.
    float facing = saturate(dot(V, N));
    float horizonFade = ReflectionParameters.z * saturate(16 * facing);
    float slopeSky = horizonFade * lerp(0.40, 0.24, facing);
    float3 waveSky = normalize(lerp(N, bumpN, slopeSky));
    float cosSky = saturate(dot(V, waveSky));
    float3 skyRay = 2 * cosSky * waveSky - V;
    float3 sky = texCUBE(skyMap, mul(-skyRay, skyFrame)).rgb;
    float grazingSky = 1 - cosSky;
    float gs2 = grazingSky * grazingSky;
    float skyWeight = lerp(ReflectionParameters.y, 1, gs2 * gs2);
    float3 result = sqrt(max(lerp(color * color, sky * sky, skyWeight), 0));
    float slopeObj = horizonFade * lerp(0.12, 0.06, facing);
    float3 waveObj = normalize(lerp(N, bumpN, slopeObj));
    float cosObj = saturate(dot(V, waveObj));
    float3 ray = 2 * cosObj * waveObj - V;
    float coverage = 0;
    float distance;
    float2 uv;
    [branch] if (strength > 0.001 && TraceMirror(N * radius, ray, radius, distance, uv)) {
        float2 edge = saturate((1 - abs(uv * 2 - 1)) * 12);
        float fade = edge.x * edge.y * saturate(10 * (1 - distance / radius));
        fade = fade * fade * (3 - 2 * fade);
        float4 scene = FilterMirror(uv, radius);

        // A hit replaces the sky at that fraction of the footprint. Blend in
        // game colour space so dark silhouettes stay visible on bright water.
        float grazingObj = 1 - cosObj;
        float sceneWeight = lerp(ReflectionParameters.w, 1, grazingObj * grazingObj * grazingObj);
        coverage = fade * scene.a;
        result = lerp(result, color, coverage) + sceneWeight * (fade * scene.rgb - color * coverage);
        coverage *= sceneWeight;
    }
    return float4(lerp(color, result, strength), coverage * strength);
}

// Older water shaders consume only the colour.
float3 ApplyWaterReflection(float3 color, samplerCUBE skyMap, float3x3 skyFrame, float3 normal, float3 toEye,
                            float3 bumpNormal, float radius) {
    return ComposeWaterReflection(color, skyMap, skyFrame, normal, toEye, bumpNormal, radius).rgb;
}

