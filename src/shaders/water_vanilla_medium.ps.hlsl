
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

struct PixelIn { float4 color : COLOR0;
float4 color1 : COLOR1;
float4 texcoord0 : TEXCOORD0;
float4 texcoord1 : TEXCOORD1;
float4 texcoord2 : TEXCOORD2;
float4 texcoord3 : TEXCOORD3;
float4 texcoord4 : TEXCOORD4;
float4 texcoord5 : TEXCOORD5;
float4 texcoord6 : TEXCOORD6;
};
struct PixelOut { float4 color : COLOR0; };
PixelOut main(PixelIn In) { PixelOut Current = (PixelOut)0;
half3 pcaNormal = PCADecompressTexture( In.texcoord0.zw, Sampler1, Sampler3, pcaTexture ).xzy * 2 - 1;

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
half   fresnel              = In.color1.g;
half   hfFade               = In.color1.a;
half2  uv                   = In.texcoord0.xy;
half2  screenPos            = In.texcoord1.xy / In.texcoord1.z + 0.5;
half   sunDrop              = In.texcoord1.w;
half3  normal               = In.texcoord2.xyz;
half   vertexAbove          = In.texcoord2.w;
half3  tangent              = In.texcoord3.xyz;
half   waterHeight          = In.texcoord3.w;
half3  binormal             = In.texcoord4.xyz;
half3  viewDir              = In.texcoord5.xyz;
half3  eyeDir               = In.texcoord6.xyz;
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
waterColor                  = waterColor * finalLightStrength;
half4 specularColor         = texCUBE( Sampler4, viewDirReflected );
#ifdef TRUELY_WATER_REFLECTION
float reflStrength = saturate(ReflectionParameters.x);
float3 waterBody = lerp(waterColor, refractColor.rgb, refractColor.a * 0.5f);
float4 mirror = ComposeWaterReflection(waterBody, Sampler4, (float3x3)viewTransform, normal, eyeDir, bumpNormal,
                                       terrainState.innerParms.w + terrainState.sphereParms.x, waterDepth,
                                       MirrorMeshLift(vertexAbove, terrainState.vCamPos.xyz, terrainState.sphereParms.xy));
waterAlpha2 = ReflectedWaterAlpha(waterAlpha2, mirror.a);
float4 scatterColor = texCUBE(Sampler4, viewDir);
float3 reflectedFinal = lerp(mirror.rgb, scatterColor.rgb, fogStrength) + scatterColor.rgb * scatterColor.a * sunDrop;
float3 vanillaFinal = lerp(waterColor, scatterColor.rgb, fogStrength) + scatterColor.rgb * scatterColor.a * sunDrop;
vanillaFinal = lerp(vanillaFinal, refractColor.rgb, refractColor.a * 0.5f);
Current.color.rgb = lerp(vanillaFinal, reflectedFinal, reflStrength);
#else
specularColor.xyz           = specularColor.rgb * specularColor.a * NDotLSat * specularAmp;
Current.color.rgb           = waterColor;
float4 scatterColor         = texCUBE( Sampler4, viewDir );
Current.color.rgb           = lerp( waterColor.rgb, scatterColor, fogStrength );
Current.color.rgb           += scatterColor.rgb * scatterColor.a * sunDrop;
Current.color.rgb			= lerp( Current.color.rgb, refractColor.rgb, refractColor.a * 0.5f );
#endif
Current.color.a             = waterAlpha2;

return Current;
}

