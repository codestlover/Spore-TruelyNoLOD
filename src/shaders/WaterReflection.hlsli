
#define TRUELY_WATER_REFLECTION 1
extern uniform float4 ReflectionParameters : register(c28);
extern uniform row_major float4x4 MirrorClip : register(c50);
extern uniform float4 MirrorDepthParameters : register(c54);
extern uniform row_major float4x4 MirrorInverse : register(c56);
extern uniform sampler2D MirrorColor : register(s6);
extern uniform sampler2D MirrorDepth : register(s9);
// The land alone, seen by the main camera. w of LandEye is the radius of its
// highest point, or 0 without this layer.
extern uniform float4 LandDepthParameters : register(c55);
extern uniform row_major float4x4 LandClip : register(c66);
extern uniform float4 LandEye : register(c70);
// Blended particles leave no depth. They count as standing in this plane.
extern uniform float4 EffectPlane : register(c71);
extern uniform sampler2D LandColor : register(s12);
extern uniform sampler2D LandDepth : register(s13);

float2 MirrorUV(float2 ndc) {
    // D3D9 rasterizes at integer pixel coordinates. Texture centres lie half
    // a texel farther along both axes.
    return ndc * float2(0.5, -0.5) + 0.5 + 0.5 * MirrorDepthParameters.zw;
}

float2 MirrorSampleNDC(float2 uv) {
    // Point depth belongs to the selected pixel, even between sample centres.
    float2 texel = MirrorDepthParameters.zw;
    return (floor(uv / texel) * texel - 0.5) * float2(2, -2);
}

float MirrorViewDepth(float depth) {
    return MirrorDepthParameters.y / (depth - MirrorDepthParameters.x);
}

bool MirrorAboveWater(float2 ndc, float depth, float radius) {
    float4 point_ = mul(float4(ndc, depth, 1), MirrorInverse);
    float water = radius * point_.w;
    return dot(point_.xyz, point_.xyz) > water * water;
}

// The vertex shader draws water on the terrain mesh. A triangle crossing
// the shore is raised at its dry vertices, even where the height map is wet.
// Undo the camera-dependent bias packed into the vertexAbove interpolant.
float MirrorMeshLift(float vertexAbove, float3 camera, float2 sphere) {
    float offset = lerp(1, 10, saturate((length(camera) - sphere.x - 100) / 500));
    return max(0, offset - vertexAbove * sphere.y);
}

float2 LandUV(float4 clip) {
    return clip.xy / clip.w * float2(0.5, -0.5) + 0.5 + 0.5 * LandDepthParameters.zw;
}

bool UnderLand(float4 clip, float3 position, float radius) {
    float depth = tex2Dlod(LandDepth, float4(LandUV(clip), 0, 0)).r;
    float scale = LandDepthParameters.y / ((depth - LandDepthParameters.x) * clip.w);
    bool under = false;
    [branch] if (depth < 1 && scale < 1) {
        float3 land = lerp(LandEye.xyz, position, scale);
        float shore = radius + 0.02;
        under = dot(land, land) > shore * shore;
    }
    return under;
}

// A planar mirror sees gentle and distant banks from underneath, where the
// game draws nothing. A reflected ray only meets land that faces the viewer,
// and no other land can stand between that point and the main camera. So the
// first sample behind this layer is a hit, with no thickness to guess.
float TraceLand(float3 origin, float3 ray, float radius, out float2 hitUV) {
    float4 start = mul(float4(origin, 1), LandClip);
    float4 step = mul(float4(ray, 0), LandClip);
    float4 inside = float4(start.w - start.x, start.w + start.x, start.w - start.y, start.w + start.y);
    float4 leaving = float4(step.x - step.w, -step.x - step.w, step.y - step.w, -step.y - step.w);
    float4 exits = inside / max(leaving, 1e-6);
    float climb = dot(origin, ray);
    float end = sqrt(max(climb * climb + LandEye.w * LandEye.w - dot(origin, origin), 0)) - climb;
    end = min(end, min(min(exits.x, exits.y), min(exits.z, exits.w)));
    hitUV = 0;
    float distance = 0;
    [branch] if (start.w > 0.01 && end > 0) {
        float4 last = start + step * end;
        float2 path = abs(last.xy / last.w - start.xy / start.w) / (2 * LandDepthParameters.zw);
        float pixels = max(max(path.x, path.y), 1);
        float walked = 0, previous = 0;
        [loop] for (int i = 0; i < 56 && walked < pixels; ++i) {
            // A shorter first step could still read the texel of the water itself.
            walked = min(walked + max(1.5, walked * 0.15), pixels);
            float s = walked / pixels;
            float t = end * s * start.w / lerp(last.w, start.w, s);
            [branch] if (UnderLand(start + step * t, origin + ray * t, radius)) {
                distance = t;
                walked = pixels;
            } else {
                previous = t;
            }
        }
        [branch] if (distance > 0) {
            [loop] for (int k = 0; k < 6; ++k) {
                float middle = (previous + distance) * 0.5;
                if (UnderLand(start + step * middle, origin + ray * middle, radius))
                    distance = middle;
                else
                    previous = middle;
            }
            hitUV = LandUV(start + step * distance);
        }
    }
    return distance;
}

float3 LandTap(float2 uv, float weight, inout float total) {
    weight *= tex2Dlod(LandDepth, float4(uv, 0, 0)).r < 1;
    total += weight;
    return tex2Dlod(LandColor, float4(uv, 0, 0)).rgb * weight;
}

// Beside the water some texels hold no land. The others stand in for them, or
// the shoreline would get a rim of sky.
float4 FilterLand(float2 uv) {
    float2 texel = LandDepthParameters.zw;
    float2 position = uv / texel - 0.5;
    float2 f = frac(position);
    float2 corner = (floor(position) + 0.5) * texel;
    float total = 0;
    float3 color = LandTap(corner, (1 - f.x) * (1 - f.y), total);
    color += LandTap(corner + float2(texel.x, 0), f.x * (1 - f.y), total);
    color += LandTap(corner + float2(0, texel.y), (1 - f.x) * f.y, total);
    color += LandTap(corner + texel, f.x * f.y, total);
    return total > 0 ? float4(color / total, 1) : 0;
}

float WindowFade(float2 uv) {
    float2 edge = saturate((1 - abs(uv * 2 - 1)) * 12);
    return edge.x * edge.y;
}

bool TraceMirror(float3 normal, float3 ray, float radius, float limit, float waterDepth, float meshLift,
                 out float distance, out float2 hitUV, out float contact) {
    float4 start = mul(float4(normal * (radius + meshLift), 1), MirrorClip);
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
    [loop] for (int i = 0; i < 96 && t <= limit; ++i) {
        float4 clip = start + step * t;
        float2 ndc = clip.xy / max(clip.w, 0.001);
        [branch] if (clip.w < 0.001 || abs(ndc.x) > 1 || abs(ndc.y) > 1) {
            t = radius + 1;
        } else {
            float perTexel = min(clip.w * clip.w / max(span, 1e-8), 1e6);
            // Strides grow along the way, so that a ray can cross the whole picture.
            float stretch = 1 + 0.02 * i;
            float pace = 1.5 * perTexel;
            float2 uv = MirrorUV(ndc);
            float depth = tex2Dlod(MirrorDepth, float4(uv, 0, 0)).r;
            float advance = clamp(emptyRun, 2.0, 4.0) * stretch * perTexel;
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
                        advance = min(max(pace, min(2.25 * stretch * perTexel, safeT * 0.4)), safeT);
                        ahead = true;
                        emptyRun = 0.0;
                        lastGap = gap;
                    } else {
                        lastGap = -1;
                    }
                } else [branch] if (gap > -thickness && MirrorAboveWater(MirrorSampleNDC(uv), depth, radius)) {
                    float low = previous;
                    float high = t;
                    [loop] for (int k = 0; k < 5; ++k) {
                        float middle = (low + high) * 0.5;
                        float4 c = start + step * middle;
                        float2 m = MirrorUV(c.xy / max(c.w, 0.001));
                        float d = tex2Dlod(MirrorDepth, float4(m, 0, 0)).r;
                        if (d < 0.99999 && c.w > MirrorViewDepth(d) - 0.05 &&
                            MirrorAboveWater(MirrorSampleNDC(m), d, radius))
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
    // At a mixed triangle the first depth sample may see past the foot of
    // the bank. Prefer a local contact even if the ray found distant foliage.
    float footprint = max(start.w * texel.y, 1e-5);
    float slope = max(dot(normal, ray), 0.05);
    float rise = distance * slope;
    contact = saturate(2 - rise / footprint);
    float depthBelow = 100 * waterDepth;
    float shoreRange = 2 + 2 * footprint / min(slope, 0.25);
    [branch] if ((distance == 0 || waterDepth > 0) && start.w > 0.001 && depthBelow < shoreRange) {
        float2 radial = (start.xy * MirrorClip[3].w - MirrorClip[3].xy * start.w) / texel;
        float2 up = radial * float2(1, -1) / max(max(abs(radial.x), abs(radial.y)), 1e-5);
        float2 pixel = floor(MirrorUV(start.xy / start.w) / MirrorDepthParameters.zw + 0.75 * up);
        float2 candidate = (pixel + 0.5) * MirrorDepthParameters.zw;
        float depth = tex2Dlod(MirrorDepth, float4(candidate, 0, 0)).r;
        float2 ndc = (pixel * MirrorDepthParameters.zw - 0.5) * float2(2, -2);
        // A texel spans more depth at grazing angles. Cap the reach near the horizon.
        float gap = abs(MirrorViewDepth(depth) - start.w);
        float reach = footprint + min(4 * footprint, depthBelow + meshLift);
        if (depth < 0.99999 && gap * clamp(slope, 0.1, 0.75) < reach && MirrorAboveWater(ndc, depth, radius)) {
            hitUV = candidate;
            contact = 1;
            distance = 0;
            return true;
        }
    }
    return distance > 0;
}

// Filter radiance and coverage together. A colour from below the waterline must
// never leak through a neighbouring object's silhouette, even on a partial hit.
float4 MirrorTap(float2 uv, float radius) {
    float depth = tex2Dlod(MirrorDepth, float4(uv, 0, 0)).r;
    float2 ndc = (uv - 0.5 - 0.5 * MirrorDepthParameters.zw) * float2(2, -2);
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

// The capture clears to transparent black. Keep colour and depth on the
// same texel to avoid dragging opaque silhouettes onto the sky. Additive
// effects need not write alpha, so use their brightest channel as coverage.
float4 MirrorParticle(float2 uv) {
    float2 texel = MirrorDepthParameters.zw;
    float2 center = (floor(uv / texel) + 0.5) * texel;
    float depth = tex2Dlod(MirrorDepth, float4(center, 0, 0)).r;
    float3 c = tex2Dlod(MirrorColor, float4(center, 0, 0)).rgb;
    return depth == 1 ? float4(c, max(c.r, max(c.g, c.b))) : 0;
}

// Alpha is the contribution of visible geometry to the final pixel. Use it to
// mask the sun glint from the sky behind reflected objects.
float4 ComposeWaterReflection(float3 color, samplerCUBE skyMap, float3x3 skyFrame, float3 normal, float3 toEye,
                              float3 bumpNormal, float radius, float waterDepth, float meshLift) {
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
    float distance, contact;
    float2 uv;
    [branch] if (strength > 0.001) {
        float3 origin = normal * (radius + meshLift);
        float2 landUV = 0;
        float land = 0;
        [branch] if (LandEye.w > radius)
            land = TraceLand(origin, ray, radius, landUV);
        float4 scene = 0;
        float fade = 0;
        bool hit = TraceMirror(normal, ray, radius, land > 0 ? land : radius, waterDepth, meshLift, distance, uv,
                               contact);
        [branch] if (!hit && land > 0) {
            // The mirror sees many banks too, with the particles before them.
            // Its own stride may stop just short of the point found here.
            float4 bank = mul(float4(origin + ray * land, 1), MirrorClip);
            uv = MirrorUV(bank.xy / max(bank.w, 0.001));
            float depth = tex2Dlod(MirrorDepth, float4(uv, 0, 0)).r;
            distance = land;
            hit = depth < 0.99999 && abs(MirrorViewDepth(depth) - bank.w) < 0.5 + bank.w * 0.004;
        }
        [branch] if (hit) {
            scene = FilterMirror(uv, radius);
            // Near a confirmed contact, use the valid part of the footprint
            // without blending in a strip of sky along the submerged edge.
            scene /= lerp(1, max(scene.a, 0.25), contact);
            fade = WindowFade(uv) * saturate(10 * (1 - distance / radius));
        } else {
            float reach = clamp((EffectPlane.w - dot(origin, EffectPlane.xyz)) / max(dot(ray, EffectPlane.xyz), 0.001),
                                0, radius);
            reach = min(reach, 2 * mul(float4(origin, 1), MirrorClip).w);
            float4 effect = mul(float4(origin + ray * reach, 1), MirrorClip);
            [branch] if (effect.w > 0.001 && (land == 0 || reach < land)) {
                uv = MirrorUV(effect.xy / effect.w);
                scene = MirrorParticle(uv);
                fade = WindowFade(uv);
            }
        }
        scene *= fade * fade * (3 - 2 * fade);
        [branch] if (land > 0) {
            fade = WindowFade(landUV);
            scene += FilterLand(landUV) * (fade * fade * (3 - 2 * fade) * (1 - scene.a));
        }

        // A hit replaces the sky at that fraction of the footprint. Blend in
        // game colour space so dark silhouettes stay visible on bright water.
        float grazingObj = 1 - cosObj;
        float sceneWeight = lerp(ReflectionParameters.w, 1, grazingObj * grazingObj * grazingObj);
        coverage = scene.a;
        result = lerp(result, color, coverage) + sceneWeight * (scene.rgb - color * coverage);
        coverage *= sceneWeight;
    }
    return float4(lerp(color, result, strength), coverage * strength);
}

// Shallow water fades into the seabed. Preserve the reflected part of a wet
// pixel through that fade while keeping the dry edge and sky-only water intact.
float ReflectedWaterAlpha(float waterAlpha, float coverage) {
    return waterAlpha > 0 ? lerp(saturate(waterAlpha), 1, coverage) : 0;
}

// Older water shaders consume only the colour.
float3 ApplyWaterReflection(float3 color, samplerCUBE skyMap, float3x3 skyFrame, float3 normal, float3 toEye,
                            float3 bumpNormal, float radius) {
    return ComposeWaterReflection(color, skyMap, skyFrame, normal, toEye, bumpNormal, radius, 0, 0).rgb;
}

