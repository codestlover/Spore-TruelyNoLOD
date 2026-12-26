
#include "WaterReflection.hlsli"
extern uniform struct { float4x4 pcaBasis0;float4x4 pcaBasis1;float4x4 pcaBasis2;float4x4 pcaBasis3;float4 pcaMean;} pcaTexture : register(c0);
extern uniform struct { float4 mDir; float4 mColor; } dirLightsWorld[4] : register(c17);
extern uniform float3x3 viewTransform : register(c25);
extern uniform struct
{
float4 vSunDir;
float4 waterColor;
float4 innerParms;
float4 vCamPos;
float4 sphereParms;
float4 camParms;
float4 illumParms;
float4 fogParms;
float4 nightLightTint;
float4 nightLightColor;
float4 duskLightColor;
float4 dayLightColor;
float4 nightShadowColor;
float4 duskShadowColor;
float4 dayShadowColor;
float4 duskDawnStartEnd;
float4x4 viewTransform;
} terrainState : register(c29);
extern uniform sampler Sampler0 : register(s0);
extern uniform sampler Sampler1 : register(s1);
extern uniform sampler Sampler2 : register(s2);
extern uniform sampler Sampler3 : register(s3);
extern uniform sampler Sampler4 : register(s4);
extern uniform sampler Sampler5 : register(s5);
struct PCAData
{
float4x4 pcaBasis0;
float4x4 pcaBasis1;
float4x4 pcaBasis2;
float4x4 pcaBasis3;
float4   pcaMean;
};
float4 PCADecompressTexture(
float2 uv0,
sampler pcaComponent0,
sampler pcaComponent1,
PCAData pcaData
)
{
float4 texture0 = tex2D( pcaComponent0, uv0 ) * 2 - 1;
float4 texture1 = tex2D( pcaComponent1, uv0 ) * 2 - 1;
float4 decompressedTexture =
mul( texture0, pcaData.pcaBasis0 ) +
mul( texture1, pcaData.pcaBasis1 ) +
pcaData.pcaMean;
return decompressedTexture / 255.0f;
}

extern uniform sampler shadowMap0 : register(s7);
extern uniform sampler shadowMap1 : register(s8);
extern uniform sampler lookupMap : register(s10);
float Shadow(float4 shadowInfo, float sharpness = 10, float bias = 0)
{
const float pi = 3.14159265;
const float4 oneOnC0 = 1.0f / float4(1.1 * pi, 6.0 * pi, -1.1 * pi, -6.0 * pi);
float2 shadowPos = shadowInfo.xy;
float shadowStrength = shadowInfo.z;
float lightDistance = saturate(shadowInfo.w);
float shadowClip;
float2 clipXY = saturate(3.0f * (1 - abs(shadowPos.xy)));
shadowClip = clipXY.x * clipXY.y;
shadowPos *= float2(0.5, -0.5);
shadowPos += float2(0.5,  0.5);
float4 b0Z = tex2D(shadowMap0, shadowPos.xy) * 2 - 1;
float4 b0D = tex2D(lookupMap, float2(0.5 * lightDistance, 0.25)) * 2 - 1;
float4 diff0 = b0D * b0Z;
float term = dot(oneOnC0, diff0);
float shadow = saturate(1.0 + bias + sharpness * term);
shadow = lerp(1, shadow, shadowClip * shadowStrength);
return shadow;
}

struct PixelIn { float4 color : COLOR0;
float4 color1 : COLOR1;
float4 texcoord0 : TEXCOORD0;
float4 texcoord1 : TEXCOORD1;
float4 texcoord2 : TEXCOORD2;
float4 texcoord3 : TEXCOORD3;
float4 texcoord4 : TEXCOORD4;
float4 texcoord5 : TEXCOORD5;
float4 texcoord6 : TEXCOORD6;
float4 texcoord7 : TEXCOORD7;
};
struct PixelOut { float4 color : COLOR0; };
PixelOut main(PixelIn In) { PixelOut Current = (PixelOut)0;
half3 pcaNormal = PCADecompressTexture( In.texcoord1.zw, Sampler1, Sampler3, pcaTexture ).xzy * 2 - 1;

pcaNormal.xyz *= In.color1.a;
#ifdef TRUELY_WATER_REFLECTION
// Keep cast shadows anchored to the surface as the wave texture scrolls.
In.texcoord0.xy += pcaNormal.xy * (0.025f * (1 - saturate(ReflectionParameters.x)));
#else
In.texcoord0.xy += pcaNormal.xy * 0.025f;
#endif

float shadow = Shadow(In.texcoord0, 100, 0);

const half foamThickness    = 50;
const half depthScale       = 0.75;
const half specularAmp      = 3.0;
const half shallowColorAmp  = 1.25;
const half alphaScale		= 100;
const half normalStrength   = 1.5;
const half absAmount        = 0.9;
const half satAmount        = 0.25;
const half midAmount        = 0.5;
half   fogStrength          = In.color.a;
half   sunDrop              = In.color1.r;
half   fresnel              = In.color1.g;
half   hfFade               = In.color1.a;
half2  uv                   = In.texcoord1.xy;
half2  screenPos            = In.texcoord2.xy / In.texcoord2.z + 0.5;
half3  normal               = In.texcoord3.xyz;
half3  tangent              = In.texcoord4.xyz;
half   waterHeight          = In.texcoord4.w;
half3  binormal             = In.texcoord5.xyz;
half2  wave                 = half2( In.texcoord2.w, In.texcoord3.w );
half2  waveBlend            = half2( In.texcoord5.w, In.texcoord7.w );
half3  viewDir              = In.texcoord6.xyz;
half   vertexAbove          = In.texcoord6.w;
half3  eyeDir               = In.texcoord7.xyz;
half2  scaledUV             = uv * 16; 
half2  uv5                  = uv * 5;
half   normalizedHeight     = tex2D( Sampler0, uv ).x * 2.0 - 1.0;
half   waterDepth           = saturate( waterHeight / 100.0f - normalizedHeight );
half	waterAlpha2         = min( waterDepth, max( vertexAbove, 0 ) ) * alphaScale;
screenPos.xy                += pcaNormal.xy * waterDepth * fresnel * 0.4;
half4 refractColor          = tex2D( Sampler5, screenPos.xy );
half3 bumpNormal            = mul( half4( pcaNormal * hfFade * normalStrength, 1 ), half4x3( tangent, binormal, half3( 0, 0, 0 ), normal ) );
half3 NDotE                 = dot( eyeDir, bumpNormal );
half3 viewDirReflected      = eyeDir - 2 * NDotE * bumpNormal;
viewDirReflected            = mul( viewDirReflected, viewTransform ); 
half3 waterColor            = terrainState.waterColor;
waterColor                  = lerp( refractColor.rgb, waterColor, saturate( fresnel - 0.5 ) );
half NDotL                  = dot( dirLightsWorld[0].mDir, bumpNormal );
half NDotLSat               = saturate( NDotL );
half NDotLAbs               = abs( NDotL );
half middle                 = 1 - NDotLAbs;
middle                      *= middle;
half finalLightStrength     = NDotLAbs * absAmount + NDotLSat * satAmount + middle * midAmount;
half foam                   = tex2D( Sampler2, scaledUV ).r;
half cut                    = tex2D( Sampler2, uv5 ).a;
half2 waveFoam              = foam * cut * waveBlend.xy * ( 1 - saturate( abs( wave.xy - waterDepth * foamThickness ) ) );
half foamI                  = waveFoam.x + waveFoam.y;
waterColor                  += foamI;
waterColor                  = waterColor * finalLightStrength;
waterColor                  += foamI;
half4 specularColor         = texCUBE( Sampler4, viewDirReflected );
#ifdef TRUELY_WATER_REFLECTION
float reflStrength = saturate(ReflectionParameters.x);
float3 waterBody = lerp(waterColor * shadow, waterColor, 0.85);
waterBody = lerp(waterBody, refractColor.rgb, refractColor.a * 0.5f);
float4 mirror = ComposeWaterReflection(waterBody, Sampler4, (float3x3)viewTransform, normal, eyeDir, bumpNormal,
                                       terrainState.innerParms.w + terrainState.sphereParms.x, waterDepth,
                                       MirrorMeshLift(vertexAbove, terrainState.vCamPos.xyz, terrainState.sphereParms.xy));
waterAlpha2 = ReflectedWaterAlpha(waterAlpha2, mirror.a);
specularColor.a *= 1 - mirror.a;
specularColor.xyz = specularColor.rgb * specularColor.a * NDotLSat * specularAmp;
float3 spec = lerp(specularColor.xyz * shadow, specularColor.xyz, 0.4);
float4 scatterColor = texCUBE(Sampler4, viewDir);
float3 reflectedFinal = lerp(mirror.rgb + spec * 0.6, scatterColor.rgb, fogStrength) + scatterColor.rgb * scatterColor.a * sunDrop;
float3 vanillaFinal = lerp(waterColor + spec, scatterColor.rgb, fogStrength) + scatterColor.rgb * scatterColor.a * sunDrop;
vanillaFinal = lerp(vanillaFinal * shadow, vanillaFinal, 0.85);
vanillaFinal = lerp(vanillaFinal, refractColor.rgb, refractColor.a * 0.5f);
Current.color.rgb = lerp(vanillaFinal, reflectedFinal, reflStrength);
#else
specularColor.xyz           = specularColor.rgb * specularColor.a * NDotLSat * specularAmp;
waterColor                  += lerp( specularColor * shadow, specularColor, 0.4 );
Current.color.rgb           = waterColor;
float4 scatterColor         = texCUBE( Sampler4, viewDir );
Current.color.rgb           = lerp( waterColor.rgb, scatterColor, fogStrength ) + scatterColor.rgb * scatterColor.a * sunDrop;
Current.color.rgb           = lerp( Current.color.rgb * shadow, Current.color.rgb, 0.85 );
Current.color.rgb			= lerp( Current.color.rgb, refractColor.rgb, refractColor.a * 0.5f );
#endif
Current.color.a             = waterAlpha2;

return Current;
}

