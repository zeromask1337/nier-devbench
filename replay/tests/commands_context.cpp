// A native Win64 COM fixture. Never load a graphics driver or open a window.
#define CINTERFACE
#include <d3d11.h>
#include <cassert>
#include <cstdio>
#include <cstring>

namespace {
using Context = ID3D11DeviceContext;
using Buffer = ID3D11Buffer;
using Resource = ID3D11Resource;
ID3D11DeviceContextVtbl table{};
ID3D11DeviceVtbl deviceTable{};
ID3D11BufferVtbl bufferTable{};
Context context{&table};
ID3D11Device device{&deviceTable};
Buffer live{&bufferTable}, staging{&bufferTable}, restored{&bufferTable};
BYTE bytes[16], original[16];
bool mapped, replay;
UINT draws, binds, clears, maps, updates, copies, unsupported;
ULONG refs = 1;

template<class... T> void noop(T...) {}
template<class T> ULONG add(T*) { return 2; }
template<class T> ULONG release(T*) { return 1; }

void setup() {
    table.AddRef = [](Context*) { return ++refs; };
    table.Release = [](Context*) { return --refs; };
    deviceTable.AddRef = add;
    deviceTable.Release = release;
    bufferTable.AddRef = add;
    bufferTable.Release = release;
    bufferTable.QueryInterface = [](Buffer* b, REFIID iid, void** out) -> HRESULT {
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_ID3D11Resource && iid != IID_ID3D11Buffer)
            return E_NOINTERFACE;
        *out = b;
        return S_OK;
    };
    bufferTable.GetType = [](Buffer*, D3D11_RESOURCE_DIMENSION* dim) { *dim = D3D11_RESOURCE_DIMENSION_BUFFER; };
    bufferTable.GetDesc = [](Buffer*, D3D11_BUFFER_DESC* d) {
        *d = {16, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    };
    deviceTable.CreateBuffer = [](ID3D11Device*, const D3D11_BUFFER_DESC* d,
                                  const D3D11_SUBRESOURCE_DATA* src, Buffer** out) -> HRESULT {
        assert(d->ByteWidth == 16);
        if (src) {
            assert(!std::memcmp(src->pSysMem, original, 16));
            *out = &restored;
        } else {
            assert(d->Usage == D3D11_USAGE_STAGING);
            *out = &staging;
        }
        return S_OK;
    };
    table.CopyResource = [](Context*, Resource* dst, Resource* src) {
        assert(!mapped && dst == (Resource*)&staging && src == (Resource*)&live);
        ++copies;
    };
    table.Map = [](Context*, Resource* r, UINT sub, D3D11_MAP type, UINT flags,
                   D3D11_MAPPED_SUBRESOURCE* m) -> HRESULT {
        assert(!mapped && !sub && !flags);
        if (type == D3D11_MAP_READ) {
            assert(r == (Resource*)&staging);
            m->pData = original;
        } else {
            assert(r == (Resource*)(replay ? &restored : &live));
            assert(copies == 1);
            ++maps;
            m->pData = bytes;
        }
        mapped = true;
        return S_OK;
    };
    table.Unmap = [](Context*, Resource*, UINT) { assert(mapped); mapped = false; };
    table.GetDevice = noop;
    table.GetPredication = noop;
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
        assert(s == 4 && n == 2 && b[0] == (replay ? &restored : &live) && !b[1]);
        assert(strides[0] == 8 && offsets[1] == 3);
        ++binds;
    };
    table.RSSetState = noop;
    table.RSSetViewports = noop;
    table.RSSetScissorRects = noop;
    table.OMSetRenderTargets = noop;
    table.OMSetDepthStencilState = noop;
    table.OMSetBlendState = noop;
    table.OMSetRenderTargetsAndUnorderedAccessViews =
        [](Context*, UINT n, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*, UINT s,
           UINT count, ID3D11UnorderedAccessView* const* v, const UINT* counts) {
        assert(n == ~0u && s == 6 && count == 1 && !v[0] && counts[0] == 42);
    };
    table.UpdateSubresource = [](Context*, Resource* r, UINT sub, const D3D11_BOX* box,
                                 const void* src, UINT, UINT) {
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
} // namespace

void runCommands(ID3D11Device*, ID3D11DeviceContext*, ID3D11Buffer*);

void preparePlayback() {
    replay = true;
    std::memset(bytes, 0, sizeof bytes);
}

void prepareBoundary(bool play) {
    replay = play;
    std::memset(bytes, 0, sizeof bytes);
}

int main(int argc, char** argv) {
    setup();
    runCommands(&device, &context, &live);
    assert(!refs && !mapped && draws == 3 && copies == 1 && clears == 3 && unsupported == 1);
    assert(maps == 9 && bytes[0] == 0x56 && bytes[6] == 0x7b && bytes[15] == 0x56);
    if (argc == 2) {
        auto done = std::fopen(argv[1], "wb");
        if (!done || std::fputs("ok", done) < 0 || std::fclose(done)) return 1;
    }
}
