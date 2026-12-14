
#include <Windows.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include "ShaderSources.hpp"

class ShaderInclude final : public ID3DInclude {
public:
    explicit ShaderInclude(const wchar_t* directory) : folder(directory) {}

    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) noexcept override {
        wchar_t path[2048];
        swprintf_s(path, L"%s/%hs", folder, name);
        HANDLE file =
            CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return E_FAIL;
        DWORD size = GetFileSize(file, nullptr), read = 0;
        char* source = static_cast<char*>(HeapAlloc(GetProcessHeap(), 0, size));
        bool loaded = source && ReadFile(file, source, size, &read, nullptr) && read == size;
        CloseHandle(file);
        if (!loaded)
            return E_FAIL;
        *data = source;
        *bytes = size;
        return S_OK;
    }

    HRESULT __stdcall Close(LPCVOID data) noexcept override {
        HeapFree(GetProcessHeap(), 0, const_cast<void*>(data));
        return S_OK;
    }

private:
    const wchar_t* folder;
};

bool Write(const wchar_t* path, const void* bytes, DWORD size) {
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    bool result = WriteFile(f, bytes, size, &written, nullptr) && written == size;
    CloseHandle(f);
    return result;
}

bool EvalConstComponent(const bool defined[256], const float defs[256][4], DWORD token, float& value) {
    const DWORD regType = ((token >> 28) & 0x7u) | (((token >> 11) & 0x3u) << 3);
    if (regType != 2u || (token & 0x2000u) != 0u)
        return false;
    const DWORD regNum = token & 0x7FFu;
    if (regNum >= 256u || !defined[regNum])
        return false;
    float v = defs[regNum][(token >> 16) & 0x3u];
    switch ((token >> 24) & 0xFu) {
    case 0u:
        break;
    case 1u:
        v = -v;
        break;
    case 11u:
        v = std::fabs(v);
        break;
    case 12u:
        v = -std::fabs(v);
        break;
    default:
        return false;
    }
    value = v;
    return true;
}

bool VerifyBreakInstructions(const void* data, DWORD size) {
    if (!data || size < 4u || (size % 4u) != 0u)
        return false;
    const DWORD* words = static_cast<const DWORD*>(data);
    const DWORD count = size / 4u;
    if ((words[0] & 0xFFFF0000u) != 0xFFFF0000u)
        return false;
    bool defined[256]{};
    float defs[256][4]{};
    for (DWORD i = 1u; i < count;) {
        const DWORD tok = words[i];
        const DWORD op = tok & 0xFFFFu;
        if (op == 0xFFFFu)
            break;
        if (op == 0xFFFEu) {
            const DWORD commentLen = (tok >> 16) & 0x7FFFu;
            if (commentLen + 1u > count - i)
                return false;
            i += 1u + commentLen;
            continue;
        }
        const DWORD cnt = (tok >> 24) & 0xFu;
        if (cnt + 1u > count - i)
            return false;
        if (op == 0x51u && cnt == 5u) {
            const DWORD dst = words[i + 1u];
            const DWORD regType = ((dst >> 28) & 0x7u) | (((dst >> 11) & 0x3u) << 3);
            const DWORD regNum = dst & 0x7FFu;
            if (regType == 2u && regNum < 256u) {
                memcpy(defs[regNum], words + i + 2u, 16);
                defined[regNum] = true;
            }
        } else if (op == 0x2Du && cnt == 2u) {
            const DWORD cmp = (tok >> 16) & 0x7u;
            const DWORD s0 = words[i + 1u];
            const DWORD s1 = words[i + 2u];
            if ((cmp == 1u || cmp == 4u || cmp == 5u) && s0 == s1)
                return false;
            float v0 = 0.0f;
            float v1 = 0.0f;
            if (EvalConstComponent(defined, defs, s0, v0) && EvalConstComponent(defined, defs, s1, v1)) {
                bool taken = true;
                switch (cmp) {
                case 1u:
                    taken = v0 > v1;
                    break;
                case 2u:
                    taken = v0 == v1;
                    break;
                case 3u:
                    taken = v0 >= v1;
                    break;
                case 4u:
                    taken = v0 < v1;
                    break;
                case 5u:
                    taken = v0 != v1;
                    break;
                case 6u:
                    taken = v0 <= v1;
                    break;
                default:
                    break;
                }
                if (!taken)
                    return false;
            }
        }
        i += 1u + cnt;
    }
    return true;
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 4)
        return 2;
    HMODULE library = LoadLibraryW(argv[3]);
    if (!library)
        return 3;
    auto compile = reinterpret_cast<pD3DCompile>(GetProcAddress(library, "D3DCompile"));
    if (!compile)
        return 3;
    CreateDirectoryW(argv[2], nullptr);
    wchar_t path[2048];
    swprintf_s(path, L"%s/WaterShaders.hpp", argv[2]);
    FILE* header = nullptr;
    if (_wfopen_s(&header, path, L"wb") || !header)
        return 4;
    fprintf(header, "\n");
    unsigned sizes[_countof(kSources)]{};
    for (unsigned i = 0; i < _countof(kSources); ++i) {
        const auto& s = kSources[i];
        swprintf_s(path, L"%s/%s", argv[1], s.file);
        HANDLE file =
            CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            fclose(header);
            return 5;
        }
        DWORD size = GetFileSize(file, nullptr), read = 0;
        char* source = static_cast<char*>(HeapAlloc(GetProcessHeap(), 0, size));
        bool loaded = source && ReadFile(file, source, size, &read, nullptr) && read == size;
        CloseHandle(file);
        if (!loaded) {
            fclose(header);
            return 5;
        }
        ID3DBlob* code = nullptr;
        ID3DBlob* messages = nullptr;
        ShaderInclude include(argv[1]);
        HRESULT hr = compile(source, size, "TruelyNoLOD-Water.hlsl", nullptr, &include, "main", s.profile,
                             D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &messages);
        HeapFree(GetProcessHeap(), 0, source);
        if (messages) {
            swprintf_s(path, L"%s/%hs.compiler.txt", argv[2], s.name);
            Write(path, messages->GetBufferPointer(), DWORD(messages->GetBufferSize()));
            messages->Release();
        }
        if (FAILED(hr) || !code) {
            fclose(header);
            return 6;
        }
        sizes[i] = unsigned(code->GetBufferSize());
        if (!strcmp(s.profile, "ps_3_0") && !VerifyBreakInstructions(code->GetBufferPointer(), sizes[i])) {
            code->Release();
            fclose(header);
            return 9;
        }
        swprintf_s(path, L"%s/%hs.bin", argv[2], s.name);
        if (!Write(path, code->GetBufferPointer(), sizes[i])) {
            code->Release();
            fclose(header);
            return 7;
        }
        fprintf(header, "static const DWORD code_%s[] = {", s.name);
        const DWORD* words = static_cast<const DWORD*>(code->GetBufferPointer());
        for (unsigned n = 0; n < sizes[i] / 4; ++n)
            fprintf(header, "%s%lu", n ? "," : "", words[n]);
        fprintf(header, "};\n");
        code->Release();
    }
    fprintf(header, "static const PixelCase kPixelCases[] = {\n");
    for (unsigned i = 0; i < _countof(kSources); ++i) {
        const auto& s = kSources[i];
        unsigned signatureSize = unsigned(strlen(s.signature)) + 1;
        if (strlen(s.hash) != 64) {
            fclose(header);
            return 8;
        }
        fprintf(header, "{\"%s\",{", s.name);
        for (unsigned j = 0; j < signatureSize; ++j)
            fprintf(header, "%s%u", j ? "," : "", unsigned(static_cast<unsigned char>(s.signature[j])));
        fprintf(header, "},%u,%u,{", signatureSize, s.originalSize);
        for (unsigned j = 0; j < 32; ++j) {
            unsigned byte = 0;
            if (sscanf_s(s.hash + 2 * j, "%2x", &byte) != 1) {
                fclose(header);
                return 8;
            }
            fprintf(header, "%s%u", j ? "," : "", byte);
        }
        fprintf(header, "},code_%s,%u},\n", s.name, sizes[i]);
    }
    fprintf(header, "};\n\n");
    bool saved = fclose(header) == 0;
    FreeLibrary(library);
    return saved ? 0 : 7;
}

