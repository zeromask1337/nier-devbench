// A small C-vtable D3D11 fixture. No driver, GPU, game or swap chain required.
#define CINTERFACE
#include <d3d11.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
template<class T, class V>
void init(V& v, REFIID type, bool resource = false) {
    static const IID iid = type;
    static const bool isResource = resource;
    v.AddRef = [](T*) -> ULONG { return 2; };
    v.Release = [](T*) -> ULONG { return 1; };
    v.QueryInterface = [](T* self, REFIID id, void** out) -> HRESULT {
        *out = nullptr;
        if (id != IID_IUnknown && id != iid && !(isResource && id == IID_ID3D11Resource))
            return E_NOINTERFACE;
        *out = self;
        return S_OK;
    };
}

template<class T, class V> void privateData(V& v) {
    static std::vector<BYTE> bytes;
    static GUID key;
    v.SetPrivateData = [](T*, REFGUID id, UINT size, const void* src) -> HRESULT {
        key = id;
        const auto* p = static_cast<const BYTE*>(src);
        bytes.assign(p, p + size);
        return S_OK;
    };
    v.GetPrivateData = [](T*, REFGUID id, UINT* size, void* dst) -> HRESULT {
        if (bytes.empty() || id != key) return DXGI_ERROR_NOT_FOUND;
        if (dst) {
            assert(*size >= bytes.size());
            std::memcpy(dst, bytes.data(), bytes.size());
        }
        *size = UINT(bytes.size());
        return S_OK;
    };
}

ID3D11Texture2DVtbl textureTable{};
ID3D11Texture2D cube{&textureTable}, staging{&textureTable}, restored{&textureTable}, msaa{&textureTable};
ID3D11Texture2D back{&textureTable}, replayBack{&textureTable}, pristine{&textureTable};
ID3D11PredicateVtbl predicateTable{};
ID3D11Predicate predicate{&predicateTable};
ID3D11Predicate* current = &predicate;
UINT cleared, saved, restoredFrames;
BYTE livePixel = 17, initialPixel = 0;
ID3D11Texture3DVtbl volumeTable{};
ID3D11Texture3D volume{&volumeTable}, stagedVolume{&volumeTable};
ID3D11BufferVtbl bufferTable{};
ID3D11Buffer buffer{&bufferTable}, stagedBuffer{&bufferTable}, savedBuffer{&bufferTable};
ID3D11Texture2D depth{&textureTable}, savedDepth{&textureTable};
UINT backupCopies, depthCopies;
ID3D11ShaderResourceViewVtbl viewTable{};
ID3D11ShaderResourceView view{&viewTable}, restoredView{&viewTable};
ID3D11DeviceVtbl deviceTable{};
ID3D11Device device{&deviceTable};
ID3D11DeviceContextVtbl contextTable{};
ID3D11DeviceContext context{&contextTable};
ID3D11InputLayoutVtbl layoutTable{};
ID3D11InputLayout layout{&layoutTable};
ID3D11VertexShaderVtbl shaderTable{};
ID3D11VertexShader shader{&shaderTable};
UINT copies, maps, unmaps, updates;
bool changed;

void setup() {
    init<ID3D11Predicate>(predicateTable, IID_ID3D11Predicate);
    init<ID3D11Device>(deviceTable, IID_ID3D11Device);
    init<ID3D11DeviceContext>(contextTable, IID_ID3D11DeviceContext);
    init<ID3D11Texture2D>(textureTable, IID_ID3D11Texture2D, true);
    init<ID3D11Texture3D>(volumeTable, IID_ID3D11Texture3D, true);
    init<ID3D11Buffer>(bufferTable, IID_ID3D11Buffer, true);
    init<ID3D11ShaderResourceView>(viewTable, IID_ID3D11ShaderResourceView);
    init<ID3D11InputLayout>(layoutTable, IID_ID3D11InputLayout);
    init<ID3D11VertexShader>(shaderTable, IID_ID3D11VertexShader);
    privateData<ID3D11InputLayout>(layoutTable);
    privateData<ID3D11VertexShader>(shaderTable);
    textureTable.GetDesc = [](ID3D11Texture2D* self, D3D11_TEXTURE2D_DESC* d) {
        if (self == &depth)
            *d = {3,2,1,1, DXGI_FORMAT_D24_UNORM_S8_UINT, {1,0}, D3D11_USAGE_DEFAULT,
                  D3D11_BIND_DEPTH_STENCIL, 0,0};
        else if (self == &msaa)
            *d = {16,16,1,1, DXGI_FORMAT_D24_UNORM_S8_UINT, {4,0}, D3D11_USAGE_DEFAULT,
                  D3D11_BIND_DEPTH_STENCIL, 0,0};
        else if (self == &back || self == &replayBack)
            *d = {3,2,1,1, DXGI_FORMAT_R8G8B8A8_UNORM, {1,0}, D3D11_USAGE_DEFAULT,
                  D3D11_BIND_RENDER_TARGET, 0,0};
        else
            *d = {8,8,4,6, DXGI_FORMAT_BC1_UNORM, {1,0}, D3D11_USAGE_IMMUTABLE,
                  D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_TEXTURECUBE};
    };
    volumeTable.GetDesc = [](ID3D11Texture3D*, D3D11_TEXTURE3D_DESC* d) {
        *d = {3,2,2,1, DXGI_FORMAT_R8_UNORM, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0,0};
    };
    bufferTable.GetDesc = [](ID3D11Buffer*, D3D11_BUFFER_DESC* d) {
        *d = {48, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0,0};
    };
    viewTable.GetResource = [](ID3D11ShaderResourceView* self, ID3D11Resource** target) {
        *target = reinterpret_cast<ID3D11Resource*>(self == &view ? &cube : &restored);
    };
    viewTable.GetDesc = [](ID3D11ShaderResourceView*, D3D11_SHADER_RESOURCE_VIEW_DESC* d) {
        *d = {};
        d->Format = DXGI_FORMAT_BC1_UNORM;
        d->ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
        d->TextureCube.MipLevels = 4;
    };
    contextTable.GetPredication = [](ID3D11DeviceContext*, ID3D11Predicate** p, BOOL* sense) {
        *p = current;
        *sense = TRUE;
    };
    contextTable.SetPredication = [](ID3D11DeviceContext*, ID3D11Predicate* p, BOOL sense) {
        assert((p == &predicate && sense == TRUE) || (!p && !sense));
        current = p;
    };
    contextTable.ClearState = [](ID3D11DeviceContext*) { current = nullptr; ++cleared; };
    contextTable.CopyResource = [](ID3D11DeviceContext*, ID3D11Resource* dst, ID3D11Resource* src) {
        assert(!current);
        auto a = reinterpret_cast<void*>(src);
        auto b = reinterpret_cast<void*>(dst);
        if ((a == &buffer && b == &savedBuffer) || (a == &savedBuffer && b == &buffer)) {
            assert((backupCopies++ == 0) == (a == &buffer));
            return;
        }
        if ((a == &depth && b == &savedDepth) || (a == &savedDepth && b == &depth)) {
            assert((depthCopies++ == 0) == (a == &depth));
            return;
        }
        if (a == &depth && b == &staging) { ++copies; return; }
        if (src == reinterpret_cast<ID3D11Resource*>(&replayBack)) {
            assert(dst == reinterpret_cast<ID3D11Resource*>(&pristine));
            initialPixel = livePixel;
            ++saved;
            return;
        }
        if (src == reinterpret_cast<ID3D11Resource*>(&pristine)) {
            assert(dst == reinterpret_cast<ID3D11Resource*>(&replayBack));
            livePixel = initialPixel;
            ++restoredFrames;
            return;
        }
        if (src == reinterpret_cast<ID3D11Resource*>(&volume))
            assert(dst == reinterpret_cast<ID3D11Resource*>(&stagedVolume));
        else if (src == reinterpret_cast<ID3D11Resource*>(&buffer))
            assert(dst == reinterpret_cast<ID3D11Resource*>(&stagedBuffer));
        else {
            assert(dst == reinterpret_cast<ID3D11Resource*>(&staging));
            assert(src == reinterpret_cast<ID3D11Resource*>(changed ? &back : &cube));
        }
        ++copies;
    };
    contextTable.Map = [](ID3D11DeviceContext*, ID3D11Resource* obj, UINT i, D3D11_MAP mode,
                          UINT, D3D11_MAPPED_SUBRESOURCE* m) -> HRESULT {
        assert(mode == D3D11_MAP_READ);
        static BYTE block[128];
        if (changed) {
            for (UINT j = 0; j < sizeof block; ++j) block[j] = BYTE(j);
            *m = {block, 16, 48};
        } else {
            assert(obj == reinterpret_cast<ID3D11Resource*>(&staging));
            std::memset(block, i, 64);
            std::memset(block + 64, i + 1, 64);
            *m = {block, 64, 128};
        }
        ++maps;
        return S_OK;
    };
    contextTable.Unmap = [](ID3D11DeviceContext*, ID3D11Resource*, UINT) { ++unmaps; };
    contextTable.UpdateSubresource = [](ID3D11DeviceContext*, ID3D11Resource* dst, UINT i,
            const D3D11_BOX* box, const void* p, UINT pitch, UINT slice) {
        assert(dst == reinterpret_cast<ID3D11Resource*>(&replayBack) && !i && !box);
        assert(pitch == 12 && slice == 24);
        for (UINT j = 0; j < 24; ++j) assert(static_cast<const BYTE*>(p)[j] == j + 4 * (j / 12));
        ++updates;
    };
    deviceTable.GetDeviceRemovedReason = [](ID3D11Device*) -> HRESULT { return S_OK; };
    deviceTable.CreateBuffer = [](ID3D11Device*, const D3D11_BUFFER_DESC* d,
                                const D3D11_SUBRESOURCE_DATA* src, ID3D11Buffer** out) -> HRESULT {
        if (d->Usage == D3D11_USAGE_DEFAULT) {
            assert(!src && d->BindFlags == D3D11_BIND_VERTEX_BUFFER && d->ByteWidth == 48);
            *out = &savedBuffer;
            return S_OK;
        }
        if (src) {
            assert(d->Usage == D3D11_USAGE_DYNAMIC && d->ByteWidth == 48);
            const auto* p = static_cast<const BYTE*>(src->pSysMem);
            for (UINT j = 0; j < 48; ++j) assert(p[j] == j);
        }
        *out = src ? &buffer : &stagedBuffer;
        return S_OK;
    };
    deviceTable.CreateTexture3D = [](ID3D11Device*, const D3D11_TEXTURE3D_DESC* d,
                                const D3D11_SUBRESOURCE_DATA* src, ID3D11Texture3D** out) -> HRESULT {
        if (src) {
            assert(d->Depth == 2 && src->SysMemPitch == 3 && src->SysMemSlicePitch == 6);
            const auto* p = static_cast<const BYTE*>(src->pSysMem);
            for (UINT j = 0; j < 12; ++j) assert(p[j] == j % 3 + j / 3 % 2 * 16 + j / 6 * 48);
        }
        *out = src ? &volume : &stagedVolume;
        return S_OK;
    };
    deviceTable.CreateTexture2D = [](ID3D11Device*, const D3D11_TEXTURE2D_DESC* d,
                                    const D3D11_SUBRESOURCE_DATA* src, ID3D11Texture2D** out) -> HRESULT {
        if (d->Usage == D3D11_USAGE_STAGING) {
            assert(!src && !d->MiscFlags && !d->BindFlags && d->CPUAccessFlags == D3D11_CPU_ACCESS_READ);
            *out = &staging;
        } else if (d->SampleDesc.Count == 1 && d->Format == DXGI_FORMAT_D24_UNORM_S8_UINT) {
            assert(d->BindFlags == D3D11_BIND_DEPTH_STENCIL);
            *out = src ? &depth : &savedDepth;
        } else if (d->Usage == D3D11_USAGE_DEFAULT && d->BindFlags == 0) {
            assert(!src && d->Width == 3 && d->Height == 2);
            *out = &pristine;
        } else if (d->SampleDesc.Count == 4) {
            assert(!src && d->BindFlags == D3D11_BIND_DEPTH_STENCIL);
            *out = &msaa;
        } else {
            assert(src && d->MipLevels == 4 && d->ArraySize == 6 && d->Usage == D3D11_USAGE_IMMUTABLE);
            assert(d->MiscFlags == D3D11_RESOURCE_MISC_TEXTURECUBE);
            for (UINT i = 0; i < 24; ++i) {
                UINT row = i % 4 ? 8 : 16, rows = i % 4 ? 1 : 2;
                assert(src[i].SysMemPitch == row && src[i].SysMemSlicePitch == row * rows);
                const auto* p = static_cast<const BYTE*>(src[i].pSysMem);
                for (UINT j = 0; j < row * rows; ++j) assert(p[j] == i + j / row);
            }
            *out = &restored;
        }
        return S_OK;
    };
    deviceTable.CreateShaderResourceView = [](ID3D11Device*, ID3D11Resource* resource,
            const D3D11_SHADER_RESOURCE_VIEW_DESC* d, ID3D11ShaderResourceView** out) -> HRESULT {
        assert(resource == reinterpret_cast<ID3D11Resource*>(&restored));
        assert(d->ViewDimension == D3D11_SRV_DIMENSION_TEXTURECUBE && d->TextureCube.MipLevels == 4);
        *out = &restoredView;
        return S_OK;
    };
    deviceTable.CreateInputLayout = [](ID3D11Device*, const D3D11_INPUT_ELEMENT_DESC* e, UINT count,
                    const void* code, SIZE_T length, ID3D11InputLayout** out) -> HRESULT {
        assert(count == 1 && !std::strcmp(e->SemanticName, "POSITION") && e->SemanticIndex == 2);
        assert(length == 4 && !std::memcmp(code, "test", 4));
        *out = &layout;
        return S_OK;
    };
    deviceTable.CreateVertexShader = [](ID3D11Device*, const void* code, SIZE_T length,
                    ID3D11ClassLinkage*, ID3D11VertexShader** out) -> HRESULT {
        assert(length == 4 && !std::memcmp(code, "test", 4));
        *out = &shader;
        return S_OK;
    };
}
} // namespace

void changeTexture() { assert(current == &predicate); changed = true; }
void changeFrame() { assert(livePixel == 17); livePixel = 92; }
void runTests(ID3D11Device*, ID3D11DeviceContext*, ID3D11ShaderResourceView*, ID3D11Texture2D*,
              ID3D11Texture2D*, ID3D11InputLayout*, ID3D11VertexShader*);
void runDataTests(ID3D11Device*, ID3D11DeviceContext*, ID3D11Texture2D*, ID3D11Texture2D*,
                  ID3D11Buffer*, ID3D11Texture3D*);
void runBackupTests(ID3D11Device*, ID3D11DeviceContext*, ID3D11Buffer*, ID3D11Texture2D*);
void runReadFailureTests(ID3D11Device*, ID3D11DeviceContext*, ID3D11Texture2D*, ID3D11Buffer*);

int main(int argc, char** argv) {
    setup();
    runTests(&device, &context, &view, &cube, &msaa, &layout, &shader);
    assert(copies == 1 && maps == 24 && unmaps == maps);
    runDataTests(&device, &context, &back, &replayBack, &buffer, &volume);
    assert(copies == 4 && maps == 27 && unmaps == maps && updates == 1);
    assert(cleared == 3 && saved == 1 && restoredFrames == 2 && livePixel == 17);
    runBackupTests(&device, &context, &buffer, &depth);
    assert(backupCopies == 3 && depthCopies == 3 && copies == 6 && maps == 29 && unmaps == maps);
    current = &predicate;
    contextTable.Map = [](ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP,
                          UINT, D3D11_MAPPED_SUBRESOURCE*) -> HRESULT { return E_FAIL; };
    runReadFailureTests(&device, &context, &back, &buffer);
    assert(copies == 8 && unmaps == 29 && current == &predicate);
    std::puts("D3D11 resource capture, replay, identity and malformed stream checks passed");
    if (argc == 2) {
        auto done = std::fopen(argv[1], "wb");
        if (!done || std::fputs("ok", done) < 0 || std::fclose(done)) return 1;
    }
}
