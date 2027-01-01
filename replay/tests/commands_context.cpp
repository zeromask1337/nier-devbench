// A native Win64 COM fixture. Never load a graphics driver or open a window.
#define CINTERFACE
#include <d3d11.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
using Context = ID3D11DeviceContext;
using Buffer = ID3D11Buffer;
using Resource = ID3D11Resource;
ID3D11DeviceContextVtbl table{};
ID3D11DeviceVtbl deviceTable{};
ID3D11BufferVtbl bufferTable{};
ID3D11QueryVtbl queryTable{};
ID3D11PredicateVtbl predicateTable{};
ID3D11Texture2DVtbl textureTable{};
Context context{&table};
ID3D11Device device{&deviceTable};
Buffer live{&bufferTable}, alias{&bufferTable}, staging{&bufferTable}, restored{&bufferTable};
Buffer cpu{&bufferTable}, replayCpu{&bufferTable};
ID3D11Query query{&queryTable}, replayQuery{&queryTable};
ID3D11Predicate predicate{&predicateTable};
ID3D11Texture2D texture{&textureTable}, stageTexture{&textureTable}, replayTexture{&textureTable};
DXGI_FORMAT format;
BYTE bytes[16], writes[16], staged[16], original[16];
bool mapped, replay, predicated, failReadback;
UINT draws, binds, clears, maps, updates, copies, unsupported, uploads, polls, nullBindings, textureUpdates;
ULONG refs = 1, liveRefs = 1;
std::string calls;

template<class... T> void noop(T...) {}
template<class T> ULONG add(T*) { return 2; }
template<class T> ULONG release(T*) { return 1; }

template<class T> void unbind(Context*, UINT slot, UINT count, T* const* objects) {
    assert(slot == 3 && count == 2);
    if (replay) assert(objects && !objects[0] && !objects[1]);
    else assert(!objects);
    ++nullBindings;
}

void setup() {
    table.AddRef = [](Context*) { return ++refs; };
    table.Release = [](Context*) { return --refs; };
    deviceTable.AddRef = add;
    deviceTable.Release = release;
    deviceTable.GetFeatureLevel = [](ID3D11Device*) { return D3D_FEATURE_LEVEL_11_0; };
    bufferTable.AddRef = [](Buffer* b) -> ULONG {
        return b == &live || b == &alias ? ++liveRefs : 2;
    };
    bufferTable.Release = [](Buffer* b) -> ULONG {
        if (b != &live && b != &alias) return 1;
        assert(liveRefs);
        return --liveRefs;
    };
    bufferTable.QueryInterface = [](Buffer* b, REFIID iid, void** out) -> HRESULT {
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_ID3D11Resource && iid != IID_ID3D11Buffer)
            return E_NOINTERFACE;
        if (b == &alias) b = &live;
        bufferTable.AddRef(b);
        *out = b;
        return S_OK;
    };
    bufferTable.GetType = [](Buffer*, D3D11_RESOURCE_DIMENSION* dim) { *dim = D3D11_RESOURCE_DIMENSION_BUFFER; };
    bufferTable.GetDesc = [](Buffer* b, D3D11_BUFFER_DESC* d) {
        *d = {16, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
        if (b == &cpu || b == &replayCpu) {
            d->Usage = D3D11_USAGE_STAGING;
            d->BindFlags = 0;
        }
    };
    deviceTable.CreateBuffer = [](ID3D11Device*, const D3D11_BUFFER_DESC* d,
                                  const D3D11_SUBRESOURCE_DATA* src, Buffer** out) -> HRESULT {
        assert(d->ByteWidth == 16);
        if (src) {
            assert(!std::memcmp(src->pSysMem, original, 16));
            *out = d->Usage == D3D11_USAGE_DYNAMIC ? &restored : &replayCpu;
        } else {
            assert(d->Usage == D3D11_USAGE_STAGING);
            *out = &staging;
        }
        return S_OK;
    };
    table.CopyResource = [](Context*, Resource* dst, Resource* src) {
        assert(!mapped);
        if (src == (Resource*)&texture) {
            assert(dst == (Resource*)&stageTexture);
            return;
        }
        assert(dst == (Resource*)&staging && (src == (Resource*)&live || src == (Resource*)&cpu));
        if (src == (Resource*)&cpu) assert(polls == 2);
        std::memcpy(staged, bytes, 16);
        std::memcpy(original, bytes, 16);
        ++copies;
    };
    table.CopySubresourceRegion = [](Context*, Resource* dst, UINT d, UINT x, UINT y, UINT z,
                                     Resource* src, UINT s, const D3D11_BOX* box) {
        assert(!mapped && !predicated && !d && !s && !x && !y && !z && !box);
        assert(dst == (Resource*)&staging && (src == (Resource*)&live || src == (Resource*)&cpu));
        std::memcpy(staged, bytes, 16);
        ++uploads;
    };
    table.Map = [](Context*, Resource* r, UINT sub, D3D11_MAP type, UINT flags,
                   D3D11_MAPPED_SUBRESOURCE* m) -> HRESULT {
        assert(!mapped);
        if (type == D3D11_MAP_READ) {
            assert(!flags);
            if (r == (Resource*)&stageTexture) {
                static BYTE data[128];
                *m = {data, 32, 128};
            } else {
                assert(r == (Resource*)&staging && !sub);
                if (failReadback) return E_FAIL;
                m->pData = staged;
            }
        } else {
            assert(!sub);
            if (type == D3D11_MAP_WRITE) {
                assert(r == (Resource*)(replay ? &replayCpu : &cpu));
                assert(flags == (replay ? 0u : UINT(D3D11_MAP_FLAG_DO_NOT_WAIT)));
                if (!replay && !polls++) return DXGI_ERROR_WAS_STILL_DRAWING;
            } else {
                assert(!flags);
                if (replay) assert(r == (Resource*)&restored && type == D3D11_MAP_WRITE_DISCARD);
                else assert(r == (Resource*)&live || r == (Resource*)&alias);
            }
            ++maps;
            if (type == D3D11_MAP_WRITE_DISCARD) std::memset(bytes, 0, sizeof bytes);
            // Write-only memory exposes no prior bytes. Commit only the
            // writes made by this fixture when the driver receives Unmap.
            std::memset(writes, 0xcc, sizeof writes);
            m->pData = writes;
        }
        mapped = true;
        return S_OK;
    };
    table.Unmap = [](Context*, Resource* r, UINT) {
        assert(mapped);
        if (r != (Resource*)&staging && r != (Resource*)&stageTexture) {
            for (UINT i = 0; i < sizeof bytes; ++i)
                if (writes[i] != 0xcc) bytes[i] = writes[i];
            std::memset(writes, 0xdd, sizeof writes);
        }
        mapped = false;
    };
    table.GetDevice = [](Context*, ID3D11Device** d) { *d = &device; };
    predicateTable.Release = release;
    table.GetPredication = [](Context*, ID3D11Predicate** p, BOOL* value) {
        *p = predicated ? &predicate : nullptr;
        *value = TRUE;
    };
    table.SetPredication = [](Context*, ID3D11Predicate* p, BOOL value) {
        assert(predicated ? !p : (p == &predicate && value));
        predicated = !predicated;
    };
    table.SOGetTargets = noop;
    table.IAGetInputLayout = noop;
    table.IAGetVertexBuffers = noop;
    table.IAGetIndexBuffer = noop;
    table.IAGetPrimitiveTopology = [](Context*, D3D11_PRIMITIVE_TOPOLOGY* p) {
        *p = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    };
    table.RSGetState = noop;
    table.RSGetViewports = [](Context*, UINT* n, D3D11_VIEWPORT*) { *n = 0; };
    table.RSGetScissorRects = [](Context*, UINT* n, D3D11_RECT*) { *n = 0; };
    table.OMGetRenderTargets = noop;
    table.OMGetRenderTargetsAndUnorderedAccessViews = noop;
    table.OMGetBlendState = noop;
    table.OMGetDepthStencilState = noop;
    table.CSGetUnorderedAccessViews = noop;
#define STAGE(prefix, type) \
    table.prefix##GetShader = [](Context*, type**, ID3D11ClassInstance**, UINT* n) { *n = 0; }; \
    table.prefix##GetShaderResources = noop; \
    table.prefix##GetSamplers = noop; \
    table.prefix##GetConstantBuffers = noop; \
    table.prefix##SetShader = noop;
    STAGE(VS, ID3D11VertexShader)
    STAGE(PS, ID3D11PixelShader)
    STAGE(HS, ID3D11HullShader)
    STAGE(DS, ID3D11DomainShader)
    STAGE(GS, ID3D11GeometryShader)
    STAGE(CS, ID3D11ComputeShader)
#undef STAGE

    table.ClearState = [](Context*) { assert(replay); ++clears; };
    table.IASetInputLayout = noop;
    table.IASetIndexBuffer = noop;
    table.IASetPrimitiveTopology = [](Context*, D3D11_PRIMITIVE_TOPOLOGY p) {
        assert(p == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    };
    table.IASetVertexBuffers = [](Context*, UINT s, UINT n, Buffer* const* b, const UINT* strides, const UINT* offsets) {
        if (!s) { assert(n == 32 && !b[0]); return; }
        if (s == 3) {
            unbind(&context, s, n, b);
            if (replay) assert(!strides[0] && !strides[1] && !offsets[0] && !offsets[1]);
            else assert(!strides && !offsets);
            return;
        }
        assert(s == 4 && n == 2 && b[0] == (replay ? &restored : &live) && !b[1]);
        assert(strides[0] == 8 && offsets[1] == 3);
        ++binds;
    };
    table.RSSetState = noop;
    table.RSSetViewports = noop;
    table.RSSetScissorRects = noop;
    table.PSSetShaderResources = unbind;
    table.VSSetConstantBuffers = unbind;
    table.PSSetSamplers = unbind;
    table.CSSetUnorderedAccessViews = [](Context* c, UINT s, UINT n,
                                         ID3D11UnorderedAccessView* const* u, const UINT* counts) {
        assert(!counts);
        unbind(c, s, n, u);
    };
    table.OMSetRenderTargets = [](Context* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView*) {
        if (n) unbind(c, 3, n, r);
    };
    table.SOSetTargets = [](Context* c, UINT n, Buffer* const* b, const UINT* offsets) {
        unbind(c, 3, n, b);
        if (replay) assert(!offsets[0] && !offsets[1]);
        else assert(!offsets);
    };
    table.OMSetDepthStencilState = noop;
    table.OMSetBlendState = noop;
    table.OMSetRenderTargetsAndUnorderedAccessViews =
        [](Context* c, UINT n, ID3D11RenderTargetView* const* views, ID3D11DepthStencilView*, UINT s,
           UINT count, ID3D11UnorderedAccessView* const* v, const UINT* counts) {
        if (n == 2) {
            unbind(c, 3, n, views);
            unbind(c, s, count, v);
            return;
        }
        assert(n == ~0u && s == 6 && count == 1 && !v[0] && counts[0] == 42);
    };
    table.UpdateSubresource = [](Context*, Resource* r, UINT sub, const D3D11_BOX* box,
                                 const void* src, UINT pitch, UINT) {
        if (!src) {
            assert(!replay && box && (box->left >= box->right || box->top >= box->bottom ||
                   box->front >= box->back));
            return;
        }
        if (r == (Resource*)(replay ? &replayTexture : &texture)) {
            const auto* p = static_cast<const BYTE*>(src);
            if (format == DXGI_FORMAT_BC1_UNORM) {
                assert(sub == 3 && box && box->right == 4 && box->bottom == 4);
                assert(!std::memcmp(src, "abcdefgh", 8));
            } else {
                UINT width = format == DXGI_FORMAT_R1_UNORM ? 2 : 12;
                assert(!sub && !box && pitch == (replay ? width : 16));
                assert(!std::memcmp(p, "abcdefghijkl", width) && !std::memcmp(p + pitch, "mnopqrstuvwx", width));
            }
            ++textureUpdates;
            return;
        }
        assert(r == (Resource*)(replay ? &restored : &live) && !sub);
        assert(box && box->left == 2 && box->right == 5 && !std::memcmp(src, "box", 3));
        ++updates;
    };
    table.DrawIndexed = [](Context*, UINT count, UINT first, INT base) {
        assert(count == 19 && first == 7 && base == -5);
        assert(!mapped && maps == 2 * (draws + 1) && bytes[0] == 0x7f && bytes[6] == 0x12);
        assert(updates == draws + 1 && binds == draws + 1);
        ++draws;
    };
    table.ExecuteCommandList = [](Context*, ID3D11CommandList*, BOOL) { ++unsupported; };
}

void setupQueries() {
    queryTable.AddRef = add;
    queryTable.Release = release;
    queryTable.QueryInterface = [](ID3D11Query* q, REFIID iid, void** out) -> HRESULT {
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_ID3D11Asynchronous && iid != IID_ID3D11Query)
            return E_NOINTERFACE;
        *out = q;
        return S_OK;
    };
    queryTable.GetDesc = [](ID3D11Query*, D3D11_QUERY_DESC* d) { *d = {D3D11_QUERY_OCCLUSION, 0}; };
    queryTable.GetDataSize = [](ID3D11Query*) -> UINT { return sizeof(UINT64); };
    deviceTable.CreateQuery = [](ID3D11Device*, const D3D11_QUERY_DESC* d, ID3D11Query** q) -> HRESULT {
        assert(d->Query == D3D11_QUERY_OCCLUSION);
        *q = &replayQuery;
        return S_OK;
    };
    table.Begin = [](Context*, ID3D11Asynchronous* q) {
        assert(q == (ID3D11Asynchronous*)(replay ? &replayQuery : &query));
        calls += 'B';
    };
    table.End = [](Context*, ID3D11Asynchronous* q) {
        assert(q == (ID3D11Asynchronous*)(replay ? &replayQuery : &query));
        calls += 'E';
    };
    table.GetData = [](Context*, ID3D11Asynchronous* q, void* data, UINT size, UINT flags) -> HRESULT {
        assert(q == (ID3D11Asynchronous*)(replay ? &replayQuery : &query));
        if (flags & ~D3D11_ASYNC_GETDATA_DONOTFLUSH) {
            assert(!replay);
            return E_INVALIDARG;
        }
        if (!data) {
            assert(!size && flags == D3D11_ASYNC_GETDATA_DONOTFLUSH);
            calls += 'p';
            return S_FALSE;
        }
        assert(size == sizeof(UINT64) && !flags);
        *static_cast<UINT64*>(data) = 42;
        calls += 'P';
        return S_OK;
    };
}

float lod;
UINT lodCalls;
void setupTextures() {
    table.GetResourceMinLOD = [](Context*, Resource* r) -> FLOAT {
        assert(r == (Resource*)(replay ? &replayTexture : &texture));
        return lod;
    };
    table.SetResourceMinLOD = [](Context*, Resource* r, FLOAT value) {
        assert(r == (Resource*)(replay ? &replayTexture : &texture));
        lod = value;
        ++lodCalls;
    };
    textureTable.AddRef = add;
    textureTable.Release = release;
    textureTable.QueryInterface = [](ID3D11Texture2D* t, REFIID iid, void** out) -> HRESULT {
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_ID3D11Resource && iid != IID_ID3D11Texture2D)
            return E_NOINTERFACE;
        *out = t;
        return S_OK;
    };
    textureTable.GetType = [](ID3D11Texture2D*, D3D11_RESOURCE_DIMENSION* dim) {
        *dim = D3D11_RESOURCE_DIMENSION_TEXTURE2D;
    };
    textureTable.GetDesc = [](ID3D11Texture2D*, D3D11_TEXTURE2D_DESC* d) {
        if (format == DXGI_FORMAT_R8_UNORM) {
            *d = {6, 2, 3, 1, format, {1,0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE,
                  0, D3D11_RESOURCE_MISC_RESOURCE_CLAMP};
            return;
        }
        const bool bc = format == DXGI_FORMAT_BC1_UNORM;
        *d = {bc ? 8u : format == DXGI_FORMAT_R1_UNORM ? 9u : 6u, bc ? 8u : 2u, bc ? 4u : 1u,
              1, format, {1,0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    };
    deviceTable.CreateTexture2D = [](ID3D11Device*, const D3D11_TEXTURE2D_DESC* d,
                                     const D3D11_SUBRESOURCE_DATA* src, ID3D11Texture2D** out) -> HRESULT {
        assert(d->Format == format);
        *out = src ? &replayTexture : &stageTexture;
        return S_OK;
    };
}
} // namespace

void runCommands(ID3D11Device*, ID3D11DeviceContext*, ID3D11Buffer*, ID3D11Buffer*);
void runExtraCommands(ID3D11Device*, ID3D11DeviceContext*, ID3D11Buffer*, ID3D11Buffer*, ID3D11Query*);

ULONG liveReferences() { return liveRefs; }
const char* queryCalls() { return calls.c_str(); }
ID3D11Texture2D* testTexture(DXGI_FORMAT f) { format = f; return &texture; }
void enablePredicate() { predicated = true; }
void checkPredicate() { assert(predicated); predicated = false; }
void failUpload(bool fail) { failReadback = fail; }
void checkWrite(BYTE fill, BYTE sixth) {
    for (UINT i = 0; i < sizeof bytes; ++i) assert(bytes[i] == (i == 6 ? sixth : fill));
}

void preparePlayback() {
    replay = true;
    std::memset(bytes, 0, sizeof bytes);
}

void prepareBoundary(bool play) {
    replay = play;
    std::memset(bytes, play ? 0 : 0x56, sizeof bytes);
}

int main(int argc, char** argv) {
    setup();
    setupQueries();
    setupTextures();
    runCommands(&device, &context, &live, &alias);
    assert(!refs && !mapped && draws == 3 && copies == 1 && clears == 3 && unsupported == 1);
    assert(liveRefs == 1 && uploads == 3 && nullBindings == 27);
    assert(maps == 9 && bytes[0] == 0x56 && bytes[6] == 0x7b && bytes[15] == 0x56);
    ++refs;
    runExtraCommands(&device, &context, &live, &cpu, &query);
    assert(!refs && !mapped && liveRefs == 1 && polls == 2 && textureUpdates == 10);
    assert(lodCalls == 6);
    if (argc == 2) {
        auto done = std::fopen(argv[1], "wb");
        if (!done || std::fputs("ok", done) < 0 || std::fclose(done)) return 1;
    }
}
