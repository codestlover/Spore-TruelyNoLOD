
#include <Windows.h>
#include <d3d9.h>
#include <wincrypt.h>
#include <detours.h>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "core/GameCode.hpp"
#include "core/HookChain.hpp"
#include "core/Hooks.hpp"
#include "reflections/PlanarMath.hpp"
#include "reflections/SeamlessLink.hpp"
#include "reflections/WaterReflections.hpp"
#include "ui/Options.hpp"

namespace WaterReflections {
namespace {
struct PixelCase {
    const char* name;
    unsigned char signature[32];
    unsigned signatureSize, originalSize;
    unsigned char originalHash[32];
    const DWORD* code;
    unsigned codeSize;
};

#include "WaterShaders.hpp"

struct Raster {
    DWORD format;
    unsigned short flags, volume;
    void* object;
    unsigned short width, height;
    unsigned char depth, levels;
    unsigned short face;
    void* parent;
    void* swapChain;
    void* data;
};

static_assert(sizeof(Raster) == 0x20);

struct Layer {
    IDirect3DTexture9* color;
    IDirect3DTexture9* depth;
    IDirect3DSurface9* depthSurface;
    Raster colorRaster, depthRaster;
    float clip[16], depthParameters[4];
    bool drawn;
};

struct PixelRecord {
    unsigned char signature[32];
    IDirect3DPixelShader9* shader;
    unsigned char rest[0x130 - 36];
};

struct ShaderVector {
    PixelRecord* begin;
    PixelRecord* end;
    PixelRecord* capacity;
};

struct WaterShader {
    IDirect3DPixelShader9* original;
    IDirect3DPixelShader9* reflected;
};

using MirrorPassFn = void(__thiscall*)(void*, void**, void*, int);
using TerrainWaterFn = void(__thiscall*)(void*, void*, int);
using SeabedFn = void(__thiscall*)(void*, void*, void*);
using QuadDrawFn = int(__thiscall*)(void*, void*, void*, int);
using SubRenderFn = void(__thiscall*)(void*, void*, int, int, void**, bool, int);
using DrawFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
using PrimitiveFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
using ResetFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

constexpr D3DFORMAT DepthTextureFormat = D3DFORMAT(MAKEFOURCC('I', 'N', 'T', 'Z'));
constexpr uint32_t ReflectionPassAddress = 0xfa5c70, TerrainWaterAddress = 0xf97fc0, SeabedAddress = 0xf984d0,
                   QuadDrawLandAddress = 0x00fb66a0, QuadDrawDecalsAddress = 0x00fb3010,
                   TerrainMaterialCacheId = 0x015b1538, TerrainMaterialCacheFace = 0x015b153c;
constexpr unsigned char ReflectionPassBytes[16] = {0x51, 0x53, 0x55, 0x56, 0x57, 0x8b, 0x3d, 0x18,
                                                   0xd9, 0x5f, 0x01, 0x8b, 0xf1, 0x68, 0x50, 0x4e};
constexpr unsigned char TerrainWaterBytes[16] = {0x83, 0xec, 0x18, 0xf6, 0x05, 0xa0, 0xa5, 0x6c,
                                                 0x01, 0x01, 0x56, 0x57, 0x8b, 0x3d, 0x18, 0xd9};
constexpr unsigned char SeabedBytes[16] = {0x53, 0x55, 0x56, 0x57, 0x8b, 0xf1, 0x8b, 0x0d,
                                           0x18, 0xd9, 0x5f, 0x01, 0x68, 0x21, 0xc3, 0xad};
constexpr unsigned char QuadDrawLandBytes[16] = {0x81, 0xec, 0x80, 0x00, 0x00, 0x00, 0x56, 0x8b,
                                                 0xf1, 0x80, 0xbe, 0x90, 0x00, 0x00, 0x00, 0x00};
constexpr unsigned char QuadDrawDecalsBytes[16] = {0x8b, 0x44, 0x24, 0x04, 0x81, 0xec, 0x9c, 0x00,
                                                   0x00, 0x00, 0x53, 0x55, 0x50, 0x8b, 0xe9, 0xe8};
constexpr uint32_t ViewerConstruct = 0x7c4040, ViewerInitialize = 0x7c4ea0, ViewerCopy = 0x7c5160,
                   ViewerSetViewport = 0x7c4b30, ViewerSetWindow = 0x7c4bd0, ViewerSetTransform = 0x7c4d10,
                   ViewerClear = 0x7c3d20, FrustumFromMatrix = 0x6ffe90, FrustumTestBox = 0x7001b0,
                   RenderManagerGlobal = 0x15fd8c0, ShaderTable = 0x16198a0, DeviceGlobal = 0x16f89d0;
constexpr size_t TerrainFrustum = 0x92c, TerrainFrustumSize = 0xf0, TerrainState = 0x4f8, TerrainStateSize = 0x260,
                 TerrainWaterLevel = 0x524, TerrainSphereRadius = 0x538, TerrainChunks = 0x190, ChunkSize = 16,
                 QuadGridN = 0x18, QuadUv = 0x20, QuadCenterDir = 0x34, QuadIsLowDetail = 0x6c, QuadBox = 0x70,
                 QuadBoxMax = 0x7c, QuadMinRadius = 0x88, QuadMaxRadius = 0x8c, QuadWaterIndices = 0x9c,
                 QuadMaskData = 0x170, QuadMaskWords = 0x174, QuadMaskRowWords = 0x178, ViewerCamera = 0x170,
                 ViewerBackground = 0x140, CameraRasters = 0x40, CameraDepth = 0x50, CameraWindow = 0x5c,
                 CameraViewport = 0x78, FrustumFromViewer = 0xc0;
constexpr int MaxFilteredGridN = 253;
constexpr float SkirtMargin = 16.0f;
constexpr int SceneLayers[] = {0x0a, 0x0c, 0x0d, 0x0e, 0x12, 0x14, 0x15};
constexpr int TerrainLayer = 8, TerrainFlags = 0x02000000;
constexpr int PlanetWorldLayer = 0x0d;
constexpr uint32_t ModelLayerVtable = 0x140d7c8, PlanetWorldLayerVtable = 0x14998f4, PlanetModelWorld = 0xb3d620,
                   SpacePlayerData = 0x16dda8c;
constexpr size_t WorldAsLayer = 0x13c, SpaceContext = 0x10;
constexpr size_t ModelLayerHorizon = 0x2b0;
constexpr int ModelPassFlags = 0x7b00;
constexpr unsigned MaxModelLayers = 8;
constexpr unsigned MaxWidth = 1280;
constexpr float MirrorGrowth = 1.5f, LandGrowth = 1.35f, RippleAmount = 0.12f;
// Minimum sky reflectance looking straight down: keeps subtle sky sheen without washing out the water.
constexpr float SkyFloor = 0.045f;
// Preserve vivid contrast against the saturated refraction and atmosphere in planet views.
constexpr float SceneReflectance = 0.75f;
constexpr float MaxAltitude = 1.2f, FadeAltitude = 0.8f;
constexpr unsigned long long IdleFrames = 30;
constexpr unsigned MaxShaders = 8, ParameterRegister = 28, ClipRegister = 50, ClipRegisters = 22,
                   SamplerCount = 4;
constexpr DWORD Samplers[SamplerCount] = {6, 9, 12, 13};
constexpr D3DSAMPLERSTATETYPE SamplerStates[6] = {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER,
                                                  D3DSAMP_ADDRESSU,  D3DSAMP_ADDRESSV,  D3DSAMP_SRGBTEXTURE};
constexpr DWORD ColorSamplerValues[6] = {D3DTEXF_LINEAR,    D3DTEXF_LINEAR,    D3DTEXF_NONE,
                                         D3DTADDRESS_CLAMP, D3DTADDRESS_CLAMP, 0};
constexpr DWORD DepthSamplerValues[6] = {D3DTEXF_POINT,     D3DTEXF_POINT,     D3DTEXF_NONE,
                                         D3DTADDRESS_CLAMP, D3DTADDRESS_CLAMP, 0};

struct WaterPassState {
    bool bound = false;
    IDirect3DPixelShader9* savedShader = nullptr;
    IDirect3DPixelShader9* reflectedShader = nullptr;
    IDirect3DBaseTexture9* oldTextures[SamplerCount]{};
    DWORD oldStates[SamplerCount][6]{};
    float oldParameters[4]{};
    float oldClip[4 * ClipRegisters]{};
};

uintptr_t base;
IDirect3DDevice9* device;
void** deviceVtable;
bool installed, failed, shuttingDown, capturing, ready, prepared, shadersReadLand;
unsigned waterDepth, shaderCount;
WaterShader shaders[MaxShaders]{};
WaterPassState waterPass{};
unsigned long long frame, lastWaterFrame;
void* lastTerrain;
float strength;

alignas(16) unsigned char viewerStorage[0x174];
char* viewer;
// The mirrored scene, and the land alone as the main camera sees it.
Layer sceneLayer{}, landLayer{};
Layer* activeLayer;
IDirect3DIndexBuffer9* coastIndices;
unsigned coastIndexCapacity;

PlanarMath::Mirror mirror{};
PlanarMath::WaterPoints waterPoints{};
float mirrorInverse[16]{}, seenView[16]{}, seenProjection[16]{}, seenVpInverse[16]{}, seenWorldPlane[4]{},
    clipPlane[4]{}, landEye[4]{}, effectPlane[4]{};
float mirrorRadius, landTop;
char* activeQuad;
bool clipValid, vpInverseValid, terrainPass, activeLandDraw;
DWORD savedClipEnable;

MirrorPassFn originalPass;
TerrainWaterFn originalWater;
SeabedFn originalSeabed;
QuadDrawFn originalQuadDrawLand;
QuadDrawFn originalQuadDrawDecals;
DrawFn originalDraw;
PrimitiveFn originalPrimitive;
ResetFn originalReset;

void* At(uint32_t address) {
    return reinterpret_cast<void*>(base + address - 0x400000);
}

template <class T> T& Global(uint32_t address) {
    return *static_cast<T*>(At(address));
}

char* PlanetWorldLayerObject() {
    char* player = Global<char*>(SpacePlayerData);
    if (!player || *reinterpret_cast<int*>(player + SpaceContext) != 0)
        return nullptr;
    void* world = reinterpret_cast<void* (*)()>(At(PlanetModelWorld))();
    if (!world)
        return nullptr;
    auto asLayer = *reinterpret_cast<char*(__thiscall**)(void*)>(*static_cast<char**>(world) + WorldAsLayer);
    char* layer = asLayer(world);
    if (!layer || *reinterpret_cast<uintptr_t*>(layer) != reinterpret_cast<uintptr_t>(At(ModelLayerVtable)))
        return nullptr;
    return layer;
}

void Disable() {
    failed = true;
    ready = false;
}

bool Hash(const void* data, DWORD size, unsigned char result[32]) {
    HCRYPTPROV provider = 0;
    HCRYPTHASH hash = 0;
    DWORD count = 32;
    bool ok = CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT | CRYPT_SILENT) &&
              CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash) &&
              CryptHashData(hash, static_cast<const BYTE*>(data), size, 0) &&
              CryptGetHashParam(hash, HP_HASHVAL, result, &count, 0) && count == 32;
    if (hash)
        CryptDestroyHash(hash);
    if (provider)
        CryptReleaseContext(provider, 0);
    return ok;
}

bool Known(IDirect3DPixelShader9* shader) {
    for (unsigned i = 0; i < shaderCount; ++i)
        if (shaders[i].original == shader)
            return true;
    return false;
}

void AddShader(IDirect3DPixelShader9* original, const DWORD* code, const char* name) {
    (void)name;
    IDirect3DPixelShader9* reflected = nullptr;
    if (!original || Known(original) || shaderCount == MaxShaders ||
        FAILED(device->CreatePixelShader(code, &reflected)))
        return;
    original->AddRef();
    shaders[shaderCount++] = {original, reflected};
}

void LinkSeamlessWater() {
    HMODULE module = GetModuleHandleW(L"SeamlessWater.dll");
    if (!module)
        return;
    auto link =
        reinterpret_cast<SeamlessWaterLinkFn>(reinterpret_cast<void*>(GetProcAddress(module, "SeamlessWater_Link")));
    const SeamlessWaterLink* water = link ? link() : nullptr;
    if (!water) {
        return;
    }
    // Shaders of contract 2 read the mirrored scene alone, from the same registers.
    if (water->contract < 2 || water->contract > ReflectionContract) {
        return;
    }
    shadersReadLand = water->contract >= 3;
    for (unsigned i = 0; i < water->count; ++i)
        AddShader(water->shaders[i].shader, water->shaders[i].reflection, water->shaders[i].name);
}

void AddGameShaders() {
    const auto& list = Global<ShaderVector>(ShaderTable);
    if (!list.begin || list.end < list.begin || list.end - list.begin > 16384)
        return;
    for (PixelRecord* record = list.begin; record != list.end; ++record) {
        bool water = false;
        for (const auto& s : kPixelCases)
            water = water || !memcmp(record->signature, s.signature, s.signatureSize);
        if (!water || !record->shader || Known(record->shader))
            continue;
        UINT size = 0;
        if (FAILED(record->shader->GetFunction(nullptr, &size)) || size < 8 || size > 65536)
            continue;
        void* bytes = HeapAlloc(GetProcessHeap(), 0, size);
        if (!bytes)
            continue;
        unsigned char hash[32];
        bool ok = SUCCEEDED(record->shader->GetFunction(bytes, &size)) && Hash(bytes, size, hash);
        HeapFree(GetProcessHeap(), 0, bytes);
        const PixelCase* match = nullptr;
        for (const auto& s : kPixelCases)
            if (ok && size == s.originalSize && !memcmp(hash, s.originalHash, 32) &&
                !memcmp(record->signature, s.signature, s.signatureSize))
                match = &s;
        if (match) {
            shadersReadLand = true;
            AddShader(record->shader, match->code, match->name);
        }
    }
}

bool PrepareShaders() {
    if (!prepared) {
        prepared = true;
        LinkSeamlessWater();
        AddGameShaders();
    }
    return shaderCount != 0;
}

void ReleaseLayer(Layer& layer) {
    if (layer.depthSurface)
        layer.depthSurface->Release();
    if (layer.depth)
        layer.depth->Release();
    if (layer.color)
        layer.color->Release();
    layer = {};
}

void ReleaseTargets() {
    ready = false;
    if (viewer) {
        char* camera = *reinterpret_cast<char**>(viewer + ViewerCamera);
        if (camera) {
            *reinterpret_cast<Raster**>(camera + CameraRasters) = nullptr;
            *reinterpret_cast<Raster**>(camera + CameraDepth) = nullptr;
        }
    }
    if (coastIndices)
        coastIndices->Release();
    coastIndices = nullptr;
    coastIndexCapacity = 0;
    ReleaseLayer(sceneLayer);
    ReleaseLayer(landLayer);
}

bool CreateLayer(Layer& layer, unsigned short width, unsigned short height) {
    if (FAILED(device->CreateTexture(width, height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT,
                                     &layer.color, nullptr)) ||
        FAILED(device->CreateTexture(width, height, 1, D3DUSAGE_DEPTHSTENCIL, DepthTextureFormat, D3DPOOL_DEFAULT,
                                     &layer.depth, nullptr)) ||
        FAILED(layer.depth->GetSurfaceLevel(0, &layer.depthSurface)))
        return false;
    layer.colorRaster.format = D3DFMT_A8R8G8B8;
    layer.colorRaster.flags = 9;
    layer.colorRaster.object = layer.color;
    layer.depthRaster.format = D3DFMT_D24S8;
    layer.depthRaster.flags = 2;
    layer.depthRaster.object = layer.depthSurface;
    Raster* rasters[] = {&layer.colorRaster, &layer.depthRaster};
    for (Raster* raster : rasters) {
        raster->width = width;
        raster->height = height;
        raster->depth = 32;
        raster->levels = 1;
    }
    layer.depthParameters[2] = 1.0f / width;
    layer.depthParameters[3] = 1.0f / height;
    return true;
}

bool EnsureTargets(unsigned short width, unsigned short height) {
    if (sceneLayer.color && sceneLayer.colorRaster.width == width && sceneLayer.colorRaster.height == height)
        return true;
    ReleaseTargets();
    if (CreateLayer(sceneLayer, width, height) && CreateLayer(landLayer, width, height))
        return true;
    ReleaseTargets();
    return false;
}

bool EnsureViewer() {
    if (viewer)
        return true;
    reinterpret_cast<void(__thiscall*)(void*)>(At(ViewerConstruct))(viewerStorage);
    if (!reinterpret_cast<bool(__thiscall*)(void*, bool)>(At(ViewerInitialize))(viewerStorage, false))
        return false;
    viewer = reinterpret_cast<char*>(viewerStorage);
    return true;
}

bool WaterInView(char* terrain, char* mainViewer) {
    alignas(16) unsigned char frustum[TerrainFrustumSize + 16];
    reinterpret_cast<void(__thiscall*)(void*, void*)>(At(FrustumFromMatrix))(frustum, mainViewer + FrustumFromViewer);
    char* begin = *reinterpret_cast<char**>(terrain + TerrainChunks);
    char* end = *reinterpret_cast<char**>(terrain + TerrainChunks + 4);
    if (!begin || end < begin || size_t(end - begin) > 16384 * ChunkSize)
        return false;
    auto test = reinterpret_cast<int(__thiscall*)(void*, const void*, const void*, int)>(At(FrustumTestBox));
    for (char* chunk = begin; chunk < end; chunk += ChunkSize) {
        char* quad = *reinterpret_cast<char**>(chunk);
        if (quad && *reinterpret_cast<int*>(quad + QuadWaterIndices) > 0 &&
            !(test(frustum, quad + QuadBox, quad + QuadBoxMax, 0) & 0x40))
            return true;
    }
    return false;
}

void ResetTerrainMaterialCache() {
    Global<int>(TerrainMaterialCacheId) = -1;
    Global<int>(TerrainMaterialCacheFace) = -1;
}

void BeginLayer(Layer& layer, const float* camera, const float window[2]) {
    char* target = *reinterpret_cast<char**>(viewer + ViewerCamera);
    auto** rasters = reinterpret_cast<Raster**>(target + CameraRasters);
    rasters[0] = &layer.colorRaster;
    rasters[1] = rasters[2] = rasters[3] = nullptr;
    *reinterpret_cast<Raster**>(target + CameraDepth) = &layer.depthRaster;
    const int rectangle[4] = {0, 0, layer.colorRaster.width, layer.colorRaster.height};
    reinterpret_cast<void(__thiscall*)(void*, const int*)>(At(ViewerSetViewport))(viewer, rectangle);
    reinterpret_cast<void(__thiscall*)(void*, float, float)>(At(ViewerSetWindow))(viewer, window[0], window[1]);
    reinterpret_cast<void(__thiscall*)(void*, const float*)>(At(ViewerSetTransform))(viewer, camera);
    memset(viewer + ViewerBackground, 0, 16);
    reinterpret_cast<bool(__thiscall*)(void*, int)>(At(ViewerClear))(viewer, 7);
    activeLayer = &layer;
    layer.drawn = false;
    clipValid = false;
    vpInverseValid = false;
}

void DrawTerrain(void* manager, SubRenderFn draw, void* stats, void** viewers) {
    ResetTerrainMaterialCache();
    terrainPass = true;
    draw(manager, stats, TerrainLayer, TerrainLayer, viewers, false, TerrainFlags);
    terrainPass = false;
    ResetTerrainMaterialCache();
}

void RenderMirror(char* terrain, char* mainViewer, void** mainViewers, void* stats) {
    ready = false;
    ++frame;
    if (terrain != lastTerrain) {
        lastTerrain = terrain;
        lastWaterFrame = frame;
    }
    if (frame - lastWaterFrame > IdleFrames)
        return;
    char* mainCamera = *reinterpret_cast<char**>(mainViewer + ViewerCamera);
    float radius = *reinterpret_cast<float*>(terrain + TerrainSphereRadius) +
                   *reinterpret_cast<float*>(terrain + TerrainWaterLevel);
    if (!mainCamera || !(radius > 1 && radius < 1.0e7f))
        return;
    const auto* source = reinterpret_cast<const float*>(mainViewer);
    float altitude = std::sqrt(PlanarMath::Dot(source + 12, source + 12)) - radius;
    if (altitude > MaxAltitude * radius)
        return;
    float fade = (MaxAltitude * radius - altitude) / ((MaxAltitude - FadeAltitude) * radius);
    strength = fade < 1 ? fade : 1;
    if (!PlanarMath::MirrorCamera(source, radius, mirror) || !WaterInView(terrain, mainViewer))
        return;
    const auto* viewport = reinterpret_cast<const D3DVIEWPORT9*>(mainCamera + CameraViewport);
    if (!viewport->Width || !viewport->Height)
        return;
    float scale = viewport->Width > MaxWidth ? float(MaxWidth) / viewport->Width : 1.0f;
    auto width = static_cast<unsigned short>(viewport->Width * scale);
    auto height = static_cast<unsigned short>(viewport->Height * scale);
    if (!EnsureTargets(width, height)) {
        Disable();
        return;
    }
    if (!EnsureViewer()) {
        Disable();
        return;
    }
    static unsigned char savedFrustum[TerrainFrustumSize], savedState[TerrainStateSize];
    memcpy(savedFrustum, terrain + TerrainFrustum, TerrainFrustumSize);
    memcpy(savedState, terrain + TerrainState, TerrainStateSize);

    reinterpret_cast<bool(__thiscall*)(void*, void*, bool, bool)>(At(ViewerCopy))(viewer, mainViewer, true, true);
    const auto* window = reinterpret_cast<const float*>(mainCamera + CameraWindow);
    float landCamera[16], mirrorCamera[16], landWindow[2], mirrorWindow[2];
    PlanarMath::FindWaterPoints(source, window, radius, waterPoints);
    PlanarMath::FitView(source, waterPoints, radius, window, LandGrowth, landCamera, landWindow);
    PlanarMath::FitView(mirror.camera, waterPoints, radius, window, MirrorGrowth, mirrorCamera, mirrorWindow);
    PlanarMath::EffectPlane(mirror, radius, effectPlane);

    device->GetRenderState(D3DRS_CLIPPLANEENABLE, &savedClipEnable);
    mirrorRadius = radius;
    landTop = 0;
    activeQuad = nullptr;
    activeLandDraw = false;
    capturing = true;
    void* manager = Global<void*>(RenderManagerGlobal);
    auto draw = *reinterpret_cast<SubRenderFn*>(*static_cast<char**>(manager) + 0x40);
    void* viewers[4];
    for (unsigned i = 0; i < 4; ++i)
        viewers[i] = mainViewers[i] ? viewer : nullptr;
    memcpy(landEye, source + 12, 3 * sizeof(float));
    landEye[3] = 0;
    if (shadersReadLand) {
        BeginLayer(landLayer, landCamera, landWindow);
        DrawTerrain(manager, draw, stats, viewers);
        if (landLayer.drawn && landTop > radius)
            landEye[3] = landTop + 1;
    }
    BeginLayer(sceneLayer, mirrorCamera, mirrorWindow);
    DrawTerrain(manager, draw, stats, viewers);
    constexpr unsigned SceneCount = sizeof(SceneLayers) / sizeof(SceneLayers[0]);
    int passFlags[SceneCount]{};
    bool otherLayer[SceneCount]{}, skipLayer[SceneCount]{};
    char* modelLayers[MaxModelLayers];
    float horizons[MaxModelLayers];
    unsigned modelCount = 0;
    const auto modelVtable = reinterpret_cast<uintptr_t>(At(ModelLayerVtable));
    char* entry = *reinterpret_cast<char**>(static_cast<char*>(manager) + 0x34c);
    char* entriesEnd = *reinterpret_cast<char**>(static_cast<char*>(manager) + 0x350);
    for (; entry && entry < entriesEnd; entry += 20) {
        char* layerObject = *reinterpret_cast<char**>(entry);
        int index = *reinterpret_cast<int*>(entry + 4);
        unsigned scene = 0;
        while (scene < SceneCount && SceneLayers[scene] != index)
            ++scene;
        if (scene == SceneCount)
            continue;
        if (index == PlanetWorldLayer && layerObject &&
            *reinterpret_cast<uintptr_t*>(layerObject) == reinterpret_cast<uintptr_t>(At(PlanetWorldLayerVtable))) {
            layerObject = PlanetWorldLayerObject();
            if (!layerObject) {
                skipLayer[scene] = true;
                continue;
            }
        }
        if (!layerObject || *reinterpret_cast<uintptr_t*>(layerObject) != modelVtable) {
            otherLayer[scene] = true;
            continue;
        }
        passFlags[scene] = ModelPassFlags;
        bool known = false;
        for (unsigned i = 0; i < modelCount; ++i)
            known = known || modelLayers[i] == layerObject;
        if (known || modelCount == MaxModelLayers)
            continue;
        modelLayers[modelCount] = layerObject;
        horizons[modelCount] = *reinterpret_cast<float*>(layerObject + ModelLayerHorizon);
        *reinterpret_cast<float*>(layerObject + ModelLayerHorizon) = 0;
        ++modelCount;
    }
    for (unsigned scene = 0; scene < SceneCount; ++scene) {
        int layer = SceneLayers[scene];
        if (skipLayer[scene])
            continue;
        draw(manager, stats, layer, layer, viewers, false, otherLayer[scene] ? 0 : passFlags[scene]);
    }
    for (unsigned i = 0; i < modelCount; ++i)
        *reinterpret_cast<float*>(modelLayers[i] + ModelLayerHorizon) = horizons[i];
    capturing = false;
    activeQuad = nullptr;
    activeLandDraw = false;
    device->SetRenderState(D3DRS_CLIPPLANEENABLE, savedClipEnable);
    memcpy(terrain + TerrainFrustum, savedFrustum, TerrainFrustumSize);
    memcpy(terrain + TerrainState, savedState, TerrainStateSize);
    activeLayer = nullptr;
    ready = sceneLayer.drawn;
}

void __fastcall ReflectionPass(void* terrain, void*, void** viewers, void* stats, int flags) {
    originalPass(terrain, viewers, stats, flags);
    if (capturing)
        return;
    ready = false;
    if (failed || shuttingDown || !TruelyOptions::Reflections() || !viewers || !viewers[0] || !device)
        return;
    if (!PrepareShaders()) {
        return;
    }
    RenderMirror(static_cast<char*>(terrain), static_cast<char*>(viewers[0]), viewers, stats);
}

IDirect3DTexture9* LayerTexture(unsigned index) {
    const Layer& layer = index < 2 ? sceneLayer : landLayer;
    return index % 2 ? layer.depth : layer.color;
}

void BeginWaterPass(IDirect3DDevice9* self, const WaterShader& water) {
    for (unsigned i = 0; i < SamplerCount; ++i) {
        waterPass.oldTextures[i] = nullptr;
        self->GetTexture(Samplers[i], &waterPass.oldTextures[i]);
        for (unsigned k = 0; k < 6; ++k)
            self->GetSamplerState(Samplers[i], SamplerStates[k], &waterPass.oldStates[i][k]);
    }
    self->GetPixelShaderConstantF(ParameterRegister, waterPass.oldParameters, 1);
    self->GetPixelShaderConstantF(ClipRegister, waterPass.oldClip, ClipRegisters);
    waterPass.savedShader = water.original;
    waterPass.reflectedShader = water.reflected;
    for (unsigned i = 0; i < SamplerCount; ++i) {
        for (unsigned k = 0; k < 6; ++k)
            self->SetSamplerState(Samplers[i], SamplerStates[k], i % 2 ? DepthSamplerValues[k] : ColorSamplerValues[k]);
        self->SetTexture(Samplers[i], LayerTexture(i));
    }
    const float parameters[4] = {strength, SkyFloor, RippleAmount, SceneReflectance};
    self->SetPixelShaderConstantF(ParameterRegister, parameters, 1);
    self->SetPixelShaderConstantF(ClipRegister, sceneLayer.clip, 4);
    self->SetPixelShaderConstantF(ClipRegister + 4, sceneLayer.depthParameters, 1);
    self->SetPixelShaderConstantF(ClipRegister + 5, landLayer.depthParameters, 1);
    self->SetPixelShaderConstantF(ClipRegister + 6, mirrorInverse, 4);
    self->SetPixelShaderConstantF(ClipRegister + 16, landLayer.clip, 4);
    self->SetPixelShaderConstantF(ClipRegister + 20, landEye, 1);
    self->SetPixelShaderConstantF(ClipRegister + 21, effectPlane, 1);
    self->SetPixelShader(water.reflected);
    waterPass.bound = true;
}

void EndWaterPass(IDirect3DDevice9* self) {
    if (!waterPass.bound)
        return;
    if (self) {
        IDirect3DPixelShader9* current = nullptr;
        if (SUCCEEDED(self->GetPixelShader(&current))) {
            bool restoreShader = current == waterPass.reflectedShader;
            if (current)
                current->Release();
            if (restoreShader)
                self->SetPixelShader(waterPass.savedShader);
        } else if (current) {
            current->Release();
        }
        for (unsigned i = 0; i < SamplerCount; ++i) {
            IDirect3DBaseTexture9* bound = nullptr;
            bool restore = true;
            if (SUCCEEDED(self->GetTexture(Samplers[i], &bound)))
                restore = bound == LayerTexture(i);
            if (bound)
                bound->Release();
            if (restore)
                self->SetTexture(Samplers[i], waterPass.oldTextures[i]);
            for (unsigned k = 0; k < 6; ++k)
                self->SetSamplerState(Samplers[i], SamplerStates[k], waterPass.oldStates[i][k]);
        }
        self->SetPixelShaderConstantF(ParameterRegister, waterPass.oldParameters, 1);
        self->SetPixelShaderConstantF(ClipRegister, waterPass.oldClip, ClipRegisters);
    }
    for (IDirect3DBaseTexture9* texture : waterPass.oldTextures)
        if (texture)
            texture->Release();
    waterPass = {};
}

void __fastcall TerrainWater(void* terrain, void*, void* stats, int flags) {
    if (capturing)
        return;
    ++waterDepth;
    originalWater(terrain, stats, flags);
    if (--waterDepth == 0 && waterPass.bound && device)
        EndWaterPass(device);
}

void __fastcall Seabed(void* terrain, void*, void* seabedViewer, void* stats) {
    if (!capturing)
        originalSeabed(terrain, seabedViewer, stats);
}

bool QuadBoundsValid(const char* quad, float& minR, float& maxR) {
    minR = *reinterpret_cast<const float*>(quad + QuadMinRadius);
    maxR = *reinterpret_cast<const float*>(quad + QuadMaxRadius);
    return std::isfinite(minR) && std::isfinite(maxR) && minR > 1.0f && maxR >= minR;
}

int __fastcall QuadDrawLand(void* quad, void*, void* quadViewer, void* stats, int flags) {
    if (!capturing || !terrainPass || shuttingDown)
        return originalQuadDrawLand(quad, quadViewer, stats, flags);
    char* prevQuad = activeQuad;
    bool prevLand = activeLandDraw;
    activeQuad = static_cast<char*>(quad);
    activeLandDraw = true;
    float low, high;
    if (activeLayer == &landLayer && QuadBoundsValid(activeQuad, low, high) && high > landTop)
        landTop = high;
    int result = originalQuadDrawLand(quad, quadViewer, stats, flags);
    activeQuad = prevQuad;
    activeLandDraw = prevLand;
    return result;
}

int __fastcall QuadDrawDecals(void* quad, void*, void* quadViewer, void* stats, int flags) {
    if (!capturing || !terrainPass || shuttingDown)
        return originalQuadDrawDecals(quad, quadViewer, stats, flags);
    char* prevQuad = activeQuad;
    bool prevLand = activeLandDraw;
    activeQuad = static_cast<char*>(quad);
    activeLandDraw = false;
    int result = originalQuadDrawDecals(quad, quadViewer, stats, flags);
    activeQuad = prevQuad;
    activeLandDraw = prevLand;
    return result;
}

enum class CoastFilterResult { PassThrough, SkipDraw, DrawFiltered };

bool EnsureCoastIndexBuffer(IDirect3DDevice9* self, unsigned neededIndices) {
    if (coastIndices && coastIndexCapacity >= neededIndices)
        return true;
    if (coastIndices) {
        coastIndices->Release();
        coastIndices = nullptr;
        coastIndexCapacity = 0;
    }
    if (FAILED(self->CreateIndexBuffer(neededIndices * sizeof(uint16_t), D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY,
                                       D3DFMT_INDEX16, D3DPOOL_DEFAULT, &coastIndices, nullptr)) ||
        !coastIndices) {
        coastIndices = nullptr;
        coastIndexCapacity = 0;
        return false;
    }
    coastIndexCapacity = neededIndices;
    return true;
}

CoastFilterResult PrepareCoastIndices(IDirect3DDevice9* self, D3DPRIMITIVETYPE type, UINT minVertex, UINT vertices,
                                      UINT& outPrimitives) {
    if (!terrainPass || !activeLandDraw || !activeQuad || type != D3DPT_TRIANGLELIST || minVertex != 0)
        return CoastFilterResult::PassThrough;
    const char* q = activeQuad;
    if (*reinterpret_cast<const unsigned char*>(q + QuadIsLowDetail))
        return CoastFilterResult::PassThrough;
    float minR, maxR;
    if (QuadBoundsValid(q, minR, maxR) && minR >= mirrorRadius + SkirtMargin)
        return CoastFilterResult::PassThrough;
    const int gridN = *reinterpret_cast<const int*>(q + QuadGridN);
    const auto* mask = *reinterpret_cast<const uint32_t* const*>(q + QuadMaskData);
    const int totalWords = *reinterpret_cast<const int*>(q + QuadMaskWords);
    const int rowWords = *reinterpret_cast<const int*>(q + QuadMaskRowWords);
    if (gridN < 1 || gridN > MaxFilteredGridN || !mask || totalWords <= 0 || rowWords <= 0)
        return CoastFilterResult::PassThrough;
    const unsigned stride = static_cast<unsigned>(gridN + 3);
    if (vertices < stride * stride)
        return CoastFilterResult::PassThrough;
    const int minRowWords = (gridN >> 5) + 1;
    const int halfWords = totalWords / 2;
    if (rowWords < minRowWords || halfWords / rowWords < gridN + 1)
        return CoastFilterResult::PassThrough;
    unsigned interiorCells = 0;
    for (int row = 1; row <= gridN; ++row) {
        const uint32_t* rowPtr = mask + row * rowWords;
        for (int col = 1; col <= gridN; ++col) {
            if ((rowPtr[col >> 5] >> (col & 31)) & 1u)
                ++interiorCells;
        }
    }
    if (interiorCells == 0)
        return CoastFilterResult::SkipDraw;
    const unsigned neededIndices = interiorCells * 6u;
    const unsigned maxChunkIndices = static_cast<unsigned>(gridN) * static_cast<unsigned>(gridN) * 6u;
    if (!EnsureCoastIndexBuffer(self, maxChunkIndices))
        return CoastFilterResult::PassThrough;
    void* mapped = nullptr;
    if (FAILED(coastIndices->Lock(0, neededIndices * sizeof(uint16_t), &mapped, D3DLOCK_DISCARD)))
        return CoastFilterResult::PassThrough;
    if (!mapped) {
        coastIndices->Unlock();
        return CoastFilterResult::PassThrough;
    }
    auto* out = static_cast<uint16_t*>(mapped);
    for (int row = 1; row <= gridN; ++row) {
        const uint32_t* rowPtr = mask + row * rowWords;
        const unsigned rowBase = static_cast<unsigned>(row) * stride;
        for (int col = 1; col <= gridN; ++col) {
            if (!((rowPtr[col >> 5] >> (col & 31)) & 1u))
                continue;
            const unsigned c = rowBase + static_cast<unsigned>(col);
            out[0] = static_cast<uint16_t>(c + 1);
            out[1] = static_cast<uint16_t>(c + stride + 1);
            out[2] = static_cast<uint16_t>(c + stride);
            out[3] = static_cast<uint16_t>(c + stride);
            out[4] = static_cast<uint16_t>(c);
            out[5] = static_cast<uint16_t>(c + 1);
            out += 6;
        }
    }
    if (FAILED(coastIndices->Unlock()))
        return CoastFilterResult::PassThrough;
    outPrimitives = interiorCells * 2u;
    return CoastFilterResult::DrawFiltered;
}

void PrepareCaptureDraw(IDirect3DDevice9* self) {
    float view[16], projection[16];
    if (FAILED(self->GetTransform(D3DTS_VIEW, reinterpret_cast<D3DMATRIX*>(view))) ||
        FAILED(self->GetTransform(D3DTS_PROJECTION, reinterpret_cast<D3DMATRIX*>(projection)))) {
        self->SetRenderState(D3DRS_CLIPPLANEENABLE, savedClipEnable & ~1u);
        return;
    }
    if (!vpInverseValid || memcmp(view, seenView, sizeof(view)) || memcmp(projection, seenProjection, sizeof(projection))) {
        memcpy(seenView, view, sizeof(view));
        memcpy(seenProjection, projection, sizeof(projection));
        float current[16];
        PlanarMath::Multiply(view, projection, current);
        vpInverseValid = PlanarMath::Inverse(current, seenVpInverse);
        if (activeLayer && !activeLayer->drawn && vpInverseValid) {
            memcpy(activeLayer->clip, current, sizeof(current));
            activeLayer->depthParameters[0] = projection[10];
            activeLayer->depthParameters[1] = projection[14];
            activeLayer->drawn = true;
            if (activeLayer == &sceneLayer)
                memcpy(mirrorInverse, seenVpInverse, sizeof(seenVpInverse));
        }
        clipValid = false;
    }
    float worldPlane[4];
    memcpy(worldPlane, mirror.clip, sizeof(worldPlane));
    if (terrainPass && activeQuad) {
        const auto* centerDir = reinterpret_cast<const float*>(activeQuad + QuadCenterDir);
        const auto* uv = reinterpret_cast<const float*>(activeQuad + QuadUv);
        float chunkPlane[4];
        if (PlanarMath::ChunkPlane(centerDir, uv[0], uv[1], uv[2], uv[3], mirrorRadius, chunkPlane))
            memcpy(worldPlane, chunkPlane, sizeof(worldPlane));
    }
    if (vpInverseValid && (!clipValid || memcmp(worldPlane, seenWorldPlane, sizeof(worldPlane)) != 0)) {
        memcpy(seenWorldPlane, worldPlane, sizeof(worldPlane));
        clipValid = PlanarMath::ClipPlaneFromInverse(seenVpInverse, worldPlane, clipPlane);
        if (clipValid)
            self->SetClipPlane(0, clipPlane);
    }
    if (clipValid)
        self->SetRenderState(D3DRS_CLIPPLANEENABLE, savedClipEnable | 1);
    else
        self->SetRenderState(D3DRS_CLIPPLANEENABLE, savedClipEnable & ~1u);
}

HRESULT WINAPI Primitive(IDirect3DDevice9* self, D3DPRIMITIVETYPE type, UINT first, UINT count) {
    if (self == device) {
        if (capturing)
            PrepareCaptureDraw(self);
        else if (waterPass.bound)
            EndWaterPass(self);
    }
    return originalPrimitive(self, type, first, count);
}

HRESULT WINAPI Draw(IDirect3DDevice9* self, D3DPRIMITIVETYPE type, INT baseVertex, UINT minVertex, UINT vertices,
                    UINT startIndex, UINT primitives) {
    if (self == device) {
        if (capturing) {
            UINT filteredPrimitives = 0;
            const CoastFilterResult coast =
                PrepareCoastIndices(self, type, minVertex, vertices, filteredPrimitives);
            if (coast == CoastFilterResult::SkipDraw)
                return D3D_OK;
            PrepareCaptureDraw(self);
            if (coast == CoastFilterResult::DrawFiltered) {
                IDirect3DIndexBuffer9* oldIb = nullptr;
                if (SUCCEEDED(self->GetIndices(&oldIb))) {
                    if (SUCCEEDED(self->SetIndices(coastIndices))) {
                        HRESULT hr =
                            originalDraw(self, type, baseVertex, minVertex, vertices, 0, filteredPrimitives);
                        self->SetIndices(oldIb);
                        if (oldIb)
                            oldIb->Release();
                        return hr;
                    }
                    if (oldIb)
                        oldIb->Release();
                }
            }
        } else if (waterDepth && shaderCount) {
            IDirect3DPixelShader9* bound = nullptr;
            if (SUCCEEDED(self->GetPixelShader(&bound)) && bound) {
                if (waterPass.bound && bound == waterPass.reflectedShader) {
                    bound->Release();
                    lastWaterFrame = frame;
                    return originalDraw(self, type, baseVertex, minVertex, vertices, startIndex, primitives);
                }
                const WaterShader* water = nullptr;
                for (unsigned i = 0; i < shaderCount; ++i)
                    if (shaders[i].original == bound)
                        water = &shaders[i];
                bound->Release();
                if (water) {
                    lastWaterFrame = frame;
                    if (ready && !failed && TruelyOptions::Reflections()) {
                        if (!waterPass.bound) {
                            BeginWaterPass(self, *water);
                        } else {
                            waterPass.savedShader = water->original;
                            waterPass.reflectedShader = water->reflected;
                            self->SetPixelShader(water->reflected);
                        }
                        return originalDraw(self, type, baseVertex, minVertex, vertices, startIndex, primitives);
                    }
                    if (waterPass.bound)
                        EndWaterPass(self);
                } else if (waterPass.bound) {
                    EndWaterPass(self);
                }
            } else {
                if (bound)
                    bound->Release();
                if (waterPass.bound)
                    EndWaterPass(self);
            }
        }
    }
    return originalDraw(self, type, baseVertex, minVertex, vertices, startIndex, primitives);
}

HRESULT WINAPI Reset(IDirect3DDevice9* self, D3DPRESENT_PARAMETERS* parameters) {
    if (self == device) {
        if (waterPass.bound) {
            for (DWORD sampler : Samplers)
                self->SetTexture(sampler, nullptr);
            EndWaterPass(nullptr);
        }
        if (coastIndices) {
            IDirect3DIndexBuffer9* boundIb = nullptr;
            bool unbind = SUCCEEDED(self->GetIndices(&boundIb)) && boundIb == coastIndices;
            if (boundIb)
                boundIb->Release();
            if (unbind)
                self->SetIndices(nullptr);
        }
        ReleaseTargets();
    }
    return originalReset(self, parameters);
}

bool Vtable(void** slot, void* value) {
    DWORD protection;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &protection))
        return false;
    InterlockedExchangePointer(slot, value);
    DWORD ignored;
    VirtualProtect(slot, sizeof(void*), protection, &ignored);
    return true;
}

template <class Fn> bool Hook(uint32_t address, const unsigned char* expected, Fn& original, void* detour) {
    void* code = At(address);
    if (GameCode::Is(address, expected, 16)) {
        original = reinterpret_cast<Fn>(code);
        LONG result = DetourTransactionBegin();
        if (!result)
            result = DetourUpdateThread(GetCurrentThread());
        if (!result)
            result = DetourAttach(reinterpret_cast<void**>(&original), detour);
        if (result) {
            DetourTransactionAbort();
            return false;
        }
        return DetourTransactionCommit() == NO_ERROR;
    }
    uintptr_t next = HookChain::ForeignTarget(code, base, GameCode::ImageSize());
    if (!next)
        return false;
    original = reinterpret_cast<Fn>(next);
    return HookChain::JumpTo(code, detour);
}
}

bool Install(uintptr_t gameBase) {
    base = gameBase;
    device = Global<IDirect3DDevice9*>(DeviceGlobal);
    if (!device)
        return false;
    D3DCAPS9 caps{};
    if (FAILED(device->GetDeviceCaps(&caps)) || !caps.MaxUserClipPlanes) {
        return false;
    }
    IDirect3D9* d3d = nullptr;
    D3DDEVICE_CREATION_PARAMETERS creation{};
    D3DDISPLAYMODE mode{};
    bool depthTextures = SUCCEEDED(device->GetDirect3D(&d3d)) && SUCCEEDED(device->GetCreationParameters(&creation)) &&
                         SUCCEEDED(device->GetDisplayMode(0, &mode)) &&
                         SUCCEEDED(d3d->CheckDeviceFormat(creation.AdapterOrdinal, creation.DeviceType, mode.Format,
                                                          D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, DepthTextureFormat));
    if (d3d)
        d3d->Release();
    if (!depthTextures) {
        return false;
    }
    if (!Hook(ReflectionPassAddress, ReflectionPassBytes, originalPass, reinterpret_cast<void*>(&ReflectionPass)) ||
        !Hook(TerrainWaterAddress, TerrainWaterBytes, originalWater, reinterpret_cast<void*>(&TerrainWater)) ||
        !Hook(SeabedAddress, SeabedBytes, originalSeabed, reinterpret_cast<void*>(&Seabed)) ||
        !Hook(QuadDrawLandAddress, QuadDrawLandBytes, originalQuadDrawLand, reinterpret_cast<void*>(&QuadDrawLand)) ||
        !Hook(QuadDrawDecalsAddress, QuadDrawDecalsBytes, originalQuadDrawDecals,
              reinterpret_cast<void*>(&QuadDrawDecals))) {
        Disable();
        return false;
    }
    deviceVtable = *reinterpret_cast<void***>(device);
    originalReset = reinterpret_cast<ResetFn>(deviceVtable[16]);
    originalPrimitive = reinterpret_cast<PrimitiveFn>(deviceVtable[81]);
    originalDraw = reinterpret_cast<DrawFn>(deviceVtable[82]);
    if (!Vtable(deviceVtable + 16, reinterpret_cast<void*>(&Reset)) ||
        !Vtable(deviceVtable + 81, reinterpret_cast<void*>(&Primitive)) ||
        !Vtable(deviceVtable + 82, reinterpret_cast<void*>(&Draw))) {
        Disable();
        return false;
    }
    installed = true;
    return true;
}

bool Capturing() {
    return capturing;
}

void Shutdown() {
    shuttingDown = true;
    ready = false;
    if (!installed)
        return;
    if (deviceVtable[82] == reinterpret_cast<void*>(&Draw))
        Vtable(deviceVtable + 82, reinterpret_cast<void*>(originalDraw));
    if (deviceVtable[81] == reinterpret_cast<void*>(&Primitive))
        Vtable(deviceVtable + 81, reinterpret_cast<void*>(originalPrimitive));
    if (deviceVtable[16] == reinterpret_cast<void*>(&Reset))
        Vtable(deviceVtable + 16, reinterpret_cast<void*>(originalReset));
    if (waterPass.bound)
        EndWaterPass(device);
    ReleaseTargets();
    for (unsigned i = 0; i < shaderCount; ++i) {
        shaders[i].original->Release();
        shaders[i].reflected->Release();
    }
    shaderCount = 0;
    installed = false;
}
}

