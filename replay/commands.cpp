#include "commands.hpp"
#include "context_device.hpp"
#include "resources.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <unordered_set>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
using Context = ID3D11DeviceContext;
using Resource = ID3D11Resource;
using Buffer = ID3D11Buffer;
using SRV = ID3D11ShaderResourceView;
using UAV = ID3D11UnorderedAccessView;
using RTV = ID3D11RenderTargetView;
using DSV = ID3D11DepthStencilView;
using Sampler = ID3D11SamplerState;
using Instance = ID3D11ClassInstance;
using Action = std::function<void(Context*)>;
using Bytes = std::vector<uint8_t>;

constexpr UINT cbSlots = D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT;
constexpr UINT samplerSlots = D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT;
constexpr UINT srvSlots = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
constexpr UINT vbSlots = D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT;
constexpr UINT rtSlots = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
constexpr UINT uavSlots = D3D11_1_UAV_SLOT_COUNT;
constexpr UINT soSlots = D3D11_SO_BUFFER_SLOT_COUNT;
constexpr UINT rsSlots = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
constexpr UINT keep = D3D11_KEEP_UNORDERED_ACCESS_VIEWS;
constexpr UINT maxBytes = 512u << 20;
constexpr UINT maxCalls = 1u << 20;
constexpr UINT maxMaps = 1024;
constexpr UINT magic = 0x31444d43; // CMD1. Bump when changing operation order or layout.

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void slots(UINT start, UINT count, UINT limit) {
    require(start <= limit && count <= limit - start, "invalid D3D11 slot range");
}

template<class T> ComPtr<T> query(IUnknown* obj) {
    ComPtr<T> result;
    require(obj && SUCCEEDED(obj->QueryInterface(IID_PPV_ARGS(&result))) && result,
            "missing D3D11 resource interface");
    return result;
}

#define STAGES(X) \
    X(VS, ID3D11VertexShader) X(PS, ID3D11PixelShader) X(GS, ID3D11GeometryShader) \
    X(HS, ID3D11HullShader) X(DS, ID3D11DomainShader) X(CS, ID3D11ComputeShader)

// These calls contain only scalars and COM objects. Derive their wire fields
// and playback signatures from the SDK member types. Only bind calls accept
// null objects (unbind). All pointer-to-array arguments have explicit codecs.
#define SIMPLE_CALLS(X) \
    X(Draw, (UINT n, UINT first), (n, first), false) \
    X(DrawIndexed, (UINT n, UINT first, INT base), (n, first, base), false) \
    X(DrawInstanced, (UINT n, UINT m, UINT first, UINT i), (n, m, first, i), false) \
    X(DrawIndexedInstanced, (UINT n, UINT m, UINT first, INT base, UINT i), (n, m, first, base, i), false) \
    X(DrawAuto, (), (), false) \
    X(DrawInstancedIndirect, (Buffer* b, UINT offset), (b, offset), false) \
    X(DrawIndexedInstancedIndirect, (Buffer* b, UINT offset), (b, offset), false) \
    X(Dispatch, (UINT x, UINT y, UINT z), (x, y, z), false) \
    X(DispatchIndirect, (Buffer* b, UINT offset), (b, offset), false) \
    X(IASetInputLayout, (ID3D11InputLayout* layout), (layout), true) \
    X(IASetIndexBuffer, (Buffer* b, DXGI_FORMAT fmt, UINT offset), (b, fmt, offset), true) \
    X(IASetPrimitiveTopology, (D3D11_PRIMITIVE_TOPOLOGY topology), (topology), false) \
    X(RSSetState, (ID3D11RasterizerState* state), (state), true) \
    X(OMSetDepthStencilState, (ID3D11DepthStencilState* state, UINT ref), (state, ref), true) \
    X(ClearDepthStencilView, (DSV* view, UINT flags, FLOAT depth, UINT8 stencil), (view, flags, depth, stencil), false) \
    X(GenerateMips, (SRV* view), (view), false) \
    X(CopyResource, (Resource* dst, Resource* src), (dst, src), false) \
    X(CopyStructureCount, (Buffer* dst, UINT offset, UAV* src), (dst, offset, src), false) \
    X(ResolveSubresource, (Resource* dst, UINT d, Resource* src, UINT s, DXGI_FORMAT fmt), (dst, d, src, s, fmt), false) \
    X(SetResourceMinLOD, (Resource* r, FLOAT lod), (r, lod), false) \
    X(Begin, (ID3D11Asynchronous* query), (query), false) \
    X(End, (ID3D11Asynchronous* query), (query), false) \
    X(SetPredication, (ID3D11Predicate* predicate, BOOL value), (predicate, value), true) \
    X(ClearState, (), (), false) \
    X(Flush, (), (), false)

#define ARRAY_CALLS(X) \
    X(IASetVertexBuffers, (UINT s, UINT n, Buffer* const* b, const UINT* strides, const UINT* offsets), (s,n,b,strides,offsets)) \
    X(OMSetRenderTargets, (UINT n, RTV* const* views, DSV* d), (n,views,d)) \
    X(OMSetRenderTargetsAndUnorderedAccessViews, (UINT n, RTV* const* views, DSV* d, UINT s, UINT m, UAV* const* u, const UINT* counts), (n,views,d,s,m,u,counts)) \
    X(CSSetUnorderedAccessViews, (UINT s, UINT n, UAV* const* u, const UINT* counts), (s,n,u,counts)) \
    X(OMSetBlendState, (ID3D11BlendState* state, const FLOAT* f, UINT mask), (state,f,mask)) \
    X(SOSetTargets, (UINT n, Buffer* const* b, const UINT* offsets), (n,b,offsets)) \
    X(RSSetViewports, (UINT n, const D3D11_VIEWPORT* v), (n,v)) \
    X(RSSetScissorRects, (UINT n, const D3D11_RECT* r), (n,r)) \
    X(ClearRenderTargetView, (RTV* v, const FLOAT* rgba), (v,rgba)) \
    X(ClearUnorderedAccessViewFloat, (UAV* v, const FLOAT* rgba), (v,rgba)) \
    X(ClearUnorderedAccessViewUint, (UAV* v, const UINT* rgba), (v,rgba)) \
    X(CopySubresourceRegion, (Resource* dst, UINT d, UINT x, UINT y, UINT z, Resource* src, UINT s, const D3D11_BOX* box), (dst,d,x,y,z,src,s,box)) \
    X(UpdateSubresource, (Resource* dst, UINT d, const D3D11_BOX* box, const void* data, UINT row, UINT depth), (dst,d,box,data,row,depth))

enum class Op : uint32_t {
#define OP(name, ...) name,
    SIMPLE_CALLS(OP)
    ARRAY_CALLS(OP)
#undef OP
#define STAGE_OPS(p, type) p##SetShader, p##SetConstantBuffers, p##SetSamplers, p##SetShaderResources,
    STAGES(STAGE_OPS)
#undef STAGE_OPS
    Map, Unmap, GetData
};

// Transfer only active pixels. Never serialize padding, pointers, or the
// caller's memory past the last row. Playback maps may have different pitches.
struct Layout {
    UINT rowBytes, rows, slices;

    UINT size() const {
        return rowBytes * rows * slices;
    }

    void check(UINT row, UINT depth) const {
        require((rows == 1 || row >= rowBytes) &&
                (slices == 1 || depth >= uint64_t(row) * (rows - 1) + rowBytes) &&
                uint64_t(depth) * (slices - 1) + uint64_t(row) * (rows - 1) + rowBytes <= maxBytes,
                "invalid upload pitch");
    }

    void copy(uint8_t* packed, void* memory, UINT row, UINT depth, bool upload) const {
        check(row, depth);
        require(memory, "missing upload data");
        for (UINT z = 0; z < slices; ++z) {
            for (UINT y = 0; y < rows; ++y) {
                auto p = static_cast<uint8_t*>(memory) + z * depth + y * row;
                if (upload) std::memcpy(p, packed, rowBytes);
                else std::memcpy(packed, p, rowBytes);
                packed += rowBytes;
            }
        }
    }
};

struct Format { UINT width, height, bytes; };
Format pixelFormat(DXGI_FORMAT f) {
    if (f >= DXGI_FORMAT_R32G32B32A32_TYPELESS && f <= DXGI_FORMAT_R32G32B32A32_SINT) return {1,1,16};
    if (f >= DXGI_FORMAT_R32G32B32_TYPELESS && f <= DXGI_FORMAT_R32G32B32_SINT) return {1,1,12};
    if (f >= DXGI_FORMAT_R16G16B16A16_TYPELESS && f <= DXGI_FORMAT_X32_TYPELESS_G8X24_UINT) return {1,1,8};
    if ((f >= DXGI_FORMAT_R10G10B10A2_TYPELESS && f <= DXGI_FORMAT_X24_TYPELESS_G8_UINT) ||
        (f >= DXGI_FORMAT_B8G8R8A8_UNORM && f <= DXGI_FORMAT_B8G8R8X8_UNORM_SRGB) ||
        f == DXGI_FORMAT_R9G9B9E5_SHAREDEXP) return {1,1,4};
    if ((f >= DXGI_FORMAT_R8G8_TYPELESS && f <= DXGI_FORMAT_R16_SINT) ||
        f == DXGI_FORMAT_B5G6R5_UNORM || f == DXGI_FORMAT_B5G5R5A1_UNORM ||
        f == DXGI_FORMAT_B4G4R4A4_UNORM) return {1,1,2};
    if (f >= DXGI_FORMAT_R8_TYPELESS && f <= DXGI_FORMAT_A8_UNORM) return {1,1,1};
    if (f == DXGI_FORMAT_R1_UNORM) return {8,1,1};
    if (f == DXGI_FORMAT_R8G8_B8G8_UNORM || f == DXGI_FORMAT_G8R8_G8B8_UNORM ||
        f == DXGI_FORMAT_YUY2) return {2,1,4};
    if ((f >= DXGI_FORMAT_BC1_TYPELESS && f <= DXGI_FORMAT_BC1_UNORM_SRGB) ||
        (f >= DXGI_FORMAT_BC4_TYPELESS && f <= DXGI_FORMAT_BC4_SNORM)) return {4,4,8};
    if ((f >= DXGI_FORMAT_BC2_TYPELESS && f <= DXGI_FORMAT_BC5_SNORM) ||
        (f >= DXGI_FORMAT_BC6H_TYPELESS && f <= DXGI_FORMAT_BC7_UNORM_SRGB)) return {4,4,16};
    throw std::runtime_error("unsupported D3D11 upload format");
}

bool emptyBox(const D3D11_BOX* b) {
    return b && (b->left >= b->right || b->top >= b->bottom || b->front >= b->back);
}

Layout layout(Resource* r, UINT sub, const D3D11_BOX* box) {
    D3D11_RESOURCE_DIMENSION dim{};
    r->GetType(&dim);
    UINT w, h = 1, d = 1, mips = 1, layers = 1;
    Format block{1,1,1};
    switch (dim) {
    case D3D11_RESOURCE_DIMENSION_BUFFER: {
        D3D11_BUFFER_DESC b{};
        query<Buffer>(r)->GetDesc(&b);
        w = b.ByteWidth;
        break;
    }
    case D3D11_RESOURCE_DIMENSION_TEXTURE1D: {
        D3D11_TEXTURE1D_DESC t{};
        query<ID3D11Texture1D>(r)->GetDesc(&t);
        w = t.Width; mips = t.MipLevels; layers = t.ArraySize;
        block = pixelFormat(t.Format);
        break;
    }
    case D3D11_RESOURCE_DIMENSION_TEXTURE2D: {
        D3D11_TEXTURE2D_DESC t{};
        query<ID3D11Texture2D>(r)->GetDesc(&t);
        require(t.SampleDesc.Count == 1, "multisampled upload");
        w = t.Width; h = t.Height; mips = t.MipLevels; layers = t.ArraySize;
        block = pixelFormat(t.Format);
        break;
    }
    case D3D11_RESOURCE_DIMENSION_TEXTURE3D: {
        D3D11_TEXTURE3D_DESC t{};
        query<ID3D11Texture3D>(r)->GetDesc(&t);
        w = t.Width; h = t.Height; d = t.Depth; mips = t.MipLevels;
        block = pixelFormat(t.Format);
        break;
    }
    default: throw std::runtime_error("unknown D3D11 upload resource");
    }
    require(mips && mips <= 32 && sub / mips < layers && w && h && d, "bad D3D11 subresource");
    for (auto extent : {&w, &h, &d}) *extent = (std::max)(1u, *extent >> (sub % mips));
    if (box) {
        const auto& b = *box;
        // A small compressed mip still occupies at least one physical block.
        auto fits = [](UINT first, UINT end, UINT size, UINT unit) {
            return first % unit == 0 && (end == size ||
                (end % unit == 0 && (end - 1) / unit <= (size - 1) / unit));
        };
        require(!emptyBox(box) && fits(b.left, b.right, w, block.width) &&
                fits(b.top, b.bottom, h, block.height) && b.back <= d, "invalid D3D11 upload box");
        w = b.right - b.left; h = b.bottom - b.top; d = b.back - b.front;
    }
    const uint64_t bytes = ((w - 1) / block.width + 1ull) * block.bytes;
    const UINT rows = (h - 1) / block.height + 1;
    require(bytes <= maxBytes / rows / d, "D3D11 upload too large");
    return {UINT(bytes), rows, d};
}

// QueryInterface may return a different resource interface for Unmap.
// The controlling IUnknown owns the object until the matching Unmap.
struct OpenMap {
    ComPtr<IUnknown> identity;
    UINT sub;
    D3D11_MAP type;

    bool dynamic() const {
        return type == D3D11_MAP_WRITE_DISCARD || type == D3D11_MAP_WRITE_NO_OVERWRITE;
    }
};

template<class T, class D, auto create>
ComPtr<Resource> staging(ID3D11Device* device, Resource* src) {
    D desc{};
    query<T>(src)->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.BindFlags = desc.MiscFlags = 0;
    if constexpr (std::is_same_v<T, Buffer>) desc.StructureByteStride = 0;
    ComPtr<T> result;
    require(SUCCEEDED((device->*create)(&desc, nullptr, result.GetAddressOf())) && result,
            "cannot create upload staging resource");
    return result;
}

// Called only after the real Unmap. Write-only mappings may be write-combined
// and need not expose the previous contents of a no-overwrite buffer at all.
void snapshotUpload(Context* ctx, Resource* src, UINT sub, Layout shape, uint8_t* dst) {
    ComPtr<ID3D11Device> device;
    ctx->GetDevice(&device);
    require(device.Get(), "missing upload device");
    D3D11_RESOURCE_DIMENSION dim{};
    src->GetType(&dim);
    ComPtr<Resource> copy;
    switch (dim) {
    case D3D11_RESOURCE_DIMENSION_BUFFER:
        copy = staging<Buffer, D3D11_BUFFER_DESC, &ID3D11Device::CreateBuffer>(device.Get(), src);
        break;
    case D3D11_RESOURCE_DIMENSION_TEXTURE1D:
        copy = staging<ID3D11Texture1D, D3D11_TEXTURE1D_DESC, &ID3D11Device::CreateTexture1D>(device.Get(), src);
        break;
    case D3D11_RESOURCE_DIMENSION_TEXTURE2D:
        copy = staging<ID3D11Texture2D, D3D11_TEXTURE2D_DESC, &ID3D11Device::CreateTexture2D>(device.Get(), src);
        break;
    case D3D11_RESOURCE_DIMENSION_TEXTURE3D:
        copy = staging<ID3D11Texture3D, D3D11_TEXTURE3D_DESC, &ID3D11Device::CreateTexture3D>(device.Get(), src);
        break;
    default: throw std::runtime_error("unknown D3D11 upload resource");
    }
    // The game's predicate must neither suppress the copy nor be lost.
    ComPtr<ID3D11Predicate> predicate;
    BOOL value{};
    ctx->GetPredication(&predicate, &value);
    if (predicate) ctx->SetPredication(nullptr, FALSE);
    ctx->CopySubresourceRegion(copy.Get(), sub, 0, 0, 0, src, sub, nullptr);
    if (predicate) ctx->SetPredication(predicate.Get(), value);
    D3D11_MAPPED_SUBRESOURCE read{};
    require(SUCCEEDED(ctx->Map(copy.Get(), sub, D3D11_MAP_READ, 0, &read)), "cannot read staged upload");
    struct Unmap {
        Context* ctx;
        Resource* copy;
        UINT sub;
        ~Unmap() { ctx->Unmap(copy, sub); }
    } unmap{ctx, copy.Get(), sub};
    shape.copy(dst, read.pData, read.RowPitch, read.DepthPitch, false);
}

template<class T>
constexpr bool wireType = std::is_arithmetic_v<T> || std::is_enum_v<T> ||
    std::is_same_v<T, D3D11_BOX> || std::is_same_v<T, D3D11_VIEWPORT> ||
    std::is_same_v<T, D3D11_RECT>;

struct Capture {
    Context* real;
    Resources& resources;
    Bytes bytes;
    UINT calls = 0;
    UINT initialCalls = 0;
    struct Pending : OpenMap {
        UINT id, flags;
        size_t idOffset;
    };
    std::vector<Pending> maps;
    const char* method = nullptr;
    std::exception_ptr failure;

    Capture(Context* c, Resources& r) : real(c), resources(r) {}

    uint8_t* reserve(size_t n) {
        size_t pos = bytes.size();
        require(n <= maxBytes - pos, "command byte limit exceeded");
        bytes.resize(pos + n);
        return bytes.data() + pos;
    }

    template<class T> void put(T v) {
        if constexpr (std::is_pointer_v<T>) {
            auto id = resources.id(v);
            require(!v || id, "missing D3D11 resource ID");
            put(id);
        } else {
            static_assert(wireType<T>);
            std::memcpy(reserve(sizeof(v)), &v, sizeof(v));
        }
    }

    template<class... T> void fields(T... values) { (put(values), ...); }

    void op(Op code) {
        require(++calls <= maxCalls, "command count limit exceeded");
        put(code);
    }

    template<class T> void array(const T* p, UINT n) {
        // Null binding arrays clear every slot in the specified range.
        require(p || !n || std::is_pointer_v<T>, "missing D3D11 array");
        for (UINT i = 0; i < n; ++i) put(p ? p[i] : T{});
    }

    void bufferValues(Buffer* const* buffers, const UINT* values, UINT n) {
        for (UINT i = 0; i < n; ++i) {
            require(values || !buffers || !buffers[i], "missing D3D11 buffer values");
            put(values ? values[i] : 0u);
        }
    }

    template<class T> void optional(const T* p) {
        put(UINT(p != nullptr));
        if (p) put(*p);
    }

#define SIMPLE(name, params, args, nullable) void name params { op(Op::name); fields args; }
    SIMPLE_CALLS(SIMPLE)
#undef SIMPLE

    template<class T> void bindings(Op code, UINT start, UINT n, T* const* objects, UINT limit) {
        slots(start, n, limit);
        op(code);
        fields(start, n);
        array(objects, n);
    }

#define STAGE(p, type) \
    void p##SetShader(type* shader, Instance* const*, UINT n) { \
        require(!n, #p "SetShader with class instances"); \
        op(Op::p##SetShader); put(shader); \
    } \
    void p##SetConstantBuffers(UINT s, UINT n, Buffer* const* b) { \
        bindings(Op::p##SetConstantBuffers, s, n, b, cbSlots); \
    } \
    void p##SetShaderResources(UINT s, UINT n, SRV* const* v) { \
        bindings(Op::p##SetShaderResources, s, n, v, srvSlots); \
    } \
    void p##SetSamplers(UINT s, UINT n, Sampler* const* a) { \
        bindings(Op::p##SetSamplers, s, n, a, samplerSlots); \
    }
    STAGES(STAGE)
#undef STAGE

    void IASetVertexBuffers(UINT s, UINT n, Buffer* const* b, const UINT* strides, const UINT* offsets) {
        bindings(Op::IASetVertexBuffers, s, n, b, vbSlots);
        bufferValues(b, strides, n);
        bufferValues(b, offsets, n);
    }

    void targets(UINT n, RTV* const* v, DSV* d) {
        slots(0, n, rtSlots);
        array(v, n);
        put(d);
    }

    void uavs(UINT s, UINT n, UAV* const* u, const UINT* counts) {
        slots(s, n, uavSlots);
        array(u, n);
        for (UINT i = 0; u && i < n; ++i) {
            if (!u[i] || (counts && counts[i] != keep)) continue;
            D3D11_UNORDERED_ACCESS_VIEW_DESC desc{};
            u[i]->GetDesc(&desc);
            require(desc.ViewDimension != D3D11_UAV_DIMENSION_BUFFER ||
                    !(desc.Buffer.Flags & (D3D11_BUFFER_UAV_FLAG_APPEND | D3D11_BUFFER_UAV_FLAG_COUNTER)),
                    "SetUnorderedAccessViews cannot restore an implicit buffer counter");
        }
        put(UINT(counts != nullptr));
        if (counts) array(counts, n);
    }

    void OMSetRenderTargets(UINT n, RTV* const* views, DSV* d) {
        op(Op::OMSetRenderTargets);
        put(n);
        targets(n, views, d);
    }

    void OMSetRenderTargetsAndUnorderedAccessViews(UINT n, RTV* const* views, DSV* d,
            UINT s, UINT m, UAV* const* u, const UINT* counts) {
        op(Op::OMSetRenderTargetsAndUnorderedAccessViews);
        fields(n, s, m);
        if (n != keep) targets(n, views, d);
        if (m != keep) uavs(s, m, u, counts);
    }

    void CSSetUnorderedAccessViews(UINT s, UINT n, UAV* const* u, const UINT* counts) {
        op(Op::CSSetUnorderedAccessViews);
        fields(s, n);
        uavs(s, n, u, counts);
    }

    void OMSetBlendState(ID3D11BlendState* state, const FLOAT* f, UINT mask) {
        op(Op::OMSetBlendState);
        fields(state, mask, UINT(f != nullptr));
        if (f) array(f, 4);
    }

    void SOSetTargets(UINT n, Buffer* const* b, const UINT* offsets) {
        slots(0, n, soSlots);
        op(Op::SOSetTargets);
        put(n);
        array(b, n);
        bufferValues(b, offsets, n);
    }

    void RSSetViewports(UINT n, const D3D11_VIEWPORT* v) {
        slots(0, n, rsSlots);
        op(Op::RSSetViewports);
        put(n);
        array(v, n);
    }

    void RSSetScissorRects(UINT n, const D3D11_RECT* r) {
        slots(0, n, rsSlots);
        op(Op::RSSetScissorRects);
        put(n);
        array(r, n);
    }

    void ClearRenderTargetView(RTV* v, const FLOAT* f) {
        op(Op::ClearRenderTargetView); put(v); array(f, 4);
    }
    void ClearUnorderedAccessViewFloat(UAV* v, const FLOAT* f) {
        op(Op::ClearUnorderedAccessViewFloat); put(v); array(f, 4);
    }
    void ClearUnorderedAccessViewUint(UAV* v, const UINT* f) {
        op(Op::ClearUnorderedAccessViewUint); put(v); array(f, 4);
    }

    void CopySubresourceRegion(Resource* dst, UINT d, UINT x, UINT y, UINT z,
                               Resource* src, UINT s, const D3D11_BOX* box) {
        if (emptyBox(box)) return;
        op(Op::CopySubresourceRegion);
        fields(dst, d, x, y, z, src, s);
        optional(box);
    }

    void UpdateSubresource(Resource* dst, UINT sub, const D3D11_BOX* box,
                           const void* src, UINT row, UINT depth) {
        if (emptyBox(box)) return;
        require(dst, "null UpdateSubresource destination");
        op(Op::UpdateSubresource);
        fields(dst, sub);
        optional(box);
        Layout shape = layout(dst, sub, box);
        put(shape.size());
        shape.copy(reserve(shape.size()), const_cast<void*>(src), row, depth, false);
    }

    void GetData(ID3D11Asynchronous* query, void* data, UINT size, UINT flags) {
        require(query && (data ? size == query->GetDataSize() : !size) && size <= 4096,
                "invalid GetData size");
        require(!(flags & ~D3D11_ASYNC_GETDATA_DONOTFLUSH), "bad GetData flags");
        op(Op::GetData);
        fields(query, size, flags);
    }

    // Dynamic writes can span Present. Emit a complete pair when the upload
    // becomes available to the GPU, even if the Map preceded capture.
    void mapped(const OpenMap& m, UINT flags, UINT id) {
        require(maps.size() < maxMaps && m.identity, "invalid mapping");
        require(m.type >= D3D11_MAP_READ && m.type <= D3D11_MAP_WRITE_NO_OVERWRITE &&
                !(flags & ~D3D11_MAP_FLAG_DO_NOT_WAIT), "invalid Map");
        Pending pending{m, id, flags, 0};
        if (!m.dynamic()) {
            op(Op::Map);
            pending.idOffset = bytes.size();
            fields(id, m.sub, m.type, flags);
        }
        maps.push_back(std::move(pending));
    }

    void Unmap(IUnknown* identity, UINT sub) {
        auto it = std::find_if(maps.begin(), maps.end(), [&](const Pending& m) {
            return m.identity.Get() == identity && m.sub == sub;
        });
        require(it != maps.end(), "Unmap without captured Map");
        auto r = query<Resource>(identity);
        if (!it->id) {
            // A nonblocking Map must reach the driver before any readback.
            // A first use here has no earlier consumers in the command stream.
            it->id = resources.id(r.Get());
            if (!it->dynamic()) std::memcpy(bytes.data() + it->idOffset, &it->id, sizeof(it->id));
        }
        auto end = it;
        if (it->dynamic()) {
            // A fresh allocation on *every* replay protects prior in-flight
            // draws. The post-Unmap snapshot includes all untouched ranges.
            op(Op::Map);
            fields(it->id, sub, D3D11_MAP_WRITE_DISCARD, it->flags);
            end = maps.end();
        }
        op(Op::Unmap);
        put(UINT(std::count_if(maps.begin(), end, [](const Pending& m) { return !m.dynamic(); })));
        if (it->type != D3D11_MAP_READ) {
            auto shape = layout(r.Get(), sub, nullptr);
            put(shape.size());
            snapshotUpload(real, r.Get(), sub, shape, reserve(shape.size()));
        }
        maps.erase(it);
    }

    void initialState();
};

// Getters return owned references. Release all of them on every exit path,
// including a failed object snapshot halfway through an array.
template<class T, UINT N = 1> struct Refs {
    T* p[N]{};
    ~Refs() { for (auto v : p) if (v) v->Release(); }
    UINT used() const {
        UINT n = N;
        while (n && !p[n - 1]) --n;
        return n;
    }
};

void Capture::initialState() {
    // This ClearState is serialized only. Do not disturb live game state.
    ClearState();
    Refs<Buffer, soSlots> so;
    real->SOGetTargets(soSlots, so.p);
    require(!so.used(), "SOGetTargets cannot recover existing stream-output offsets");
    Refs<ID3D11Predicate> pred;
    BOOL value{};
    real->GetPredication(pred.p, &value);
    require(!pred.p[0], "GetPredication depends on an earlier frame");

    Refs<ID3D11InputLayout> il;
    real->IAGetInputLayout(il.p);
    IASetInputLayout(il.p[0]);
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    real->IAGetPrimitiveTopology(&topology);
    IASetPrimitiveTopology(topology);
    Refs<Buffer> index;
    DXGI_FORMAT fmt{};
    UINT offset{};
    real->IAGetIndexBuffer(index.p, &fmt, &offset);
    IASetIndexBuffer(index.p[0], fmt, offset);
    Refs<Buffer, vbSlots> vertices;
    UINT strides[vbSlots]{}, offsets[vbSlots]{};
    real->IAGetVertexBuffers(0, vbSlots, vertices.p, strides, offsets);
    IASetVertexBuffers(0, vbSlots, vertices.p, strides, offsets);

    Refs<ID3D11RasterizerState> raster;
    real->RSGetState(raster.p);
    RSSetState(raster.p[0]);
    UINT n = rsSlots;
    D3D11_VIEWPORT viewports[rsSlots]{};
    real->RSGetViewports(&n, viewports);
    RSSetViewports(n, viewports);
    n = rsSlots;
    D3D11_RECT rects[rsSlots]{};
    real->RSGetScissorRects(&n, rects);
    RSSetScissorRects(n, rects);

    Refs<ID3D11BlendState> blend;
    FLOAT factors[4]{};
    UINT mask{}, ref{};
    real->OMGetBlendState(blend.p, factors, &mask);
    OMSetBlendState(blend.p[0], factors, mask);
    Refs<ID3D11DepthStencilState> depth;
    real->OMGetDepthStencilState(depth.p, &ref);
    OMSetDepthStencilState(depth.p[0], ref);

    Refs<ID3D11Device> device;
    real->GetDevice(device.p);
    const UINT limit = device.p[0] && device.p[0]->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1
        ? uavSlots : D3D11_PS_CS_UAV_REGISTER_COUNT;
    Refs<RTV, rtSlots> rt;
    Refs<DSV> ds;
    Refs<UAV, uavSlots> om, cs;
    real->OMGetRenderTargets(rtSlots, rt.p, ds.p);
    real->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, limit, om.p);
    real->CSGetUnorderedAccessViews(0, limit, cs.p);
    UINT first = rt.used();
    if (om.used()) {
        require(first <= om.used(), "overlapping OM bindings");
        OMSetRenderTargetsAndUnorderedAccessViews(first, rt.p, ds.p[0], first,
                                                om.used() - first, om.p + first, nullptr);
    } else OMSetRenderTargets(first, rt.p, ds.p[0]);
    if (cs.used()) CSSetUnorderedAccessViews(0, cs.used(), cs.p, nullptr);

#define INITIAL_STAGE(prefix, type) { \
        Refs<type> shader; \
        Refs<Instance, D3D11_SHADER_MAX_INTERFACES> classes; \
        UINT count = D3D11_SHADER_MAX_INTERFACES; \
        real->prefix##GetShader(shader.p, classes.p, &count); \
        prefix##SetShader(shader.p[0], classes.p, classes.used()); \
        Refs<Buffer, cbSlots> cb; \
        real->prefix##GetConstantBuffers(0, cbSlots, cb.p); \
        if (cb.used()) prefix##SetConstantBuffers(0, cb.used(), cb.p); \
        Refs<SRV, srvSlots> srv; \
        real->prefix##GetShaderResources(0, srvSlots, srv.p); \
        if (srv.used()) prefix##SetShaderResources(0, srv.used(), srv.p); \
        Refs<Sampler, samplerSlots> samplers; \
        real->prefix##GetSamplers(0, samplerSlots, samplers.p); \
        if (samplers.used()) prefix##SetSamplers(0, samplers.used(), samplers.p); \
    }
    STAGES(INITIAL_STAGE)
#undef INITIAL_STAGE
}

struct Mapping {
    Resource* resource;
    UINT sub;
    D3D11_MAP type;
    Layout shape;
    D3D11_MAPPED_SUBRESOURCE memory{};
};

struct Playback {
    Bytes bytes;
    std::vector<Action> actions;
    // Keep mapping addresses stable between a Map and its matching Unmap,
    // including nested maps and failures partway through playback.
    std::vector<std::unique_ptr<Mapping>> maps;
};

struct Reader {
    Resources& resources;
    Playback& frame;
    std::vector<Mapping*> active;
    std::unordered_set<ID3D11Asynchronous*> ended;
    std::unordered_set<Resource*> discarded;
    size_t pos = 0;

    uint8_t* take(size_t n) {
        require(n <= frame.bytes.size() - pos, "truncated D3D11 command");
        auto p = frame.bytes.data() + pos;
        pos += n;
        return p;
    }

    Op operation{};
    UINT resourceSlot = 0;

    // This is a conservative write set, computed at decode time. A view
    // bound as an output is treated as writable even if no draw follows.
    template<class T> void note(uint32_t id) {
        using Access = Resources::Access;
        if constexpr (std::is_same_v<T, SRV*>) {
            resources.use(id, operation == Op::GenerateMips ? Access::Modify : Access::Read);
        } else if constexpr (std::is_same_v<T, RTV*> || std::is_same_v<T, DSV*> || std::is_same_v<T, UAV*>) {
            resources.use(id, Access::Modify);
        } else if constexpr (std::is_same_v<T, Buffer*>) {
            const bool output = operation == Op::SOSetTargets || operation == Op::CopyStructureCount;
            resources.use(id, output ? Access::Modify : Access::Read);
        } else if constexpr (std::is_same_v<T, Resource*>) {
            // Copy and resolve destinations precede their sources.
            const bool output = operation != Op::SetResourceMinLOD && resourceSlot++ == 0;
            resources.use(id, output ? Access::Modify : Access::Read);
        }
    }

    template<class T> T get(bool nullable = false) {
        if constexpr (std::is_pointer_v<T>) {
            auto id = get<uint32_t>();
            auto obj = resources.get<std::remove_pointer_t<T>>(id);
            require(obj || (!id && nullable), "missing D3D11 command object");
            note<T>(id);
            return obj;
        } else {
            static_assert(wireType<T>);
            T v;
            std::memcpy(&v, take(sizeof(v)), sizeof(v));
            return v;
        }
    }

    bool present() {
        UINT flag = get<UINT>();
        require(flag <= 1, "bad optional argument flag");
        return flag != 0;
    }

    std::optional<D3D11_BOX> box() {
        if (present()) return get<D3D11_BOX>();
        return {};
    }

    template<class T> std::vector<T> array(UINT n, UINT limit) {
        slots(0, n, limit);
        std::vector<T> a(n);
        for (auto& v : a) v = get<T>(true);
        return a;
    }

    template<class... T> Action simple(void (STDMETHODCALLTYPE Context::*fn)(T...), [[maybe_unused]] bool nullable) {
        // List initialization sequences reads in D3D argument order.
        std::tuple<T...> args{get<T>(nullable)...};
        if constexpr (std::is_same_v<decltype(args), std::tuple<ID3D11Asynchronous*>>) {
            if (fn == &Context::End) ended.insert(std::get<0>(args));
            if (fn == &Context::Begin) ended.erase(std::get<0>(args));
        }
        return [fn, args](Context* c) {
            std::apply([&](auto... a) { (c->*fn)(a...); }, args);
        };
    }

    template<class T> Action bindings(void (STDMETHODCALLTYPE Context::*fn)(UINT, UINT, T* const*),
                                      UINT limit) {
        UINT s = get<UINT>(), n = get<UINT>();
        slots(s, n, limit);
        auto a = array<T*>(n, limit);
        return [=](Context* c) { (c->*fn)(s, n, a.data()); };
    }

    template<class V, class T> Action clear(void (STDMETHODCALLTYPE Context::*fn)(V*, const T*)) {
        auto view = get<V*>();
        auto values = array<T>(4, 4);
        return [=](Context* c) { (c->*fn)(view, values.data()); };
    }

    Action map() {
        auto id = get<uint32_t>();
        auto r = resources.get<Resource>(id);
        require(r, "missing Map resource");
        UINT sub = get<UINT>();
        auto type = get<D3D11_MAP>();
        UINT flags = get<UINT>();
        require(active.size() < maxMaps && type >= D3D11_MAP_READ && type <= D3D11_MAP_WRITE_NO_OVERWRITE &&
                !(flags & ~D3D11_MAP_FLAG_DO_NOT_WAIT), "invalid Map");
        for (auto m : active) require(m->resource != r || m->sub != sub, "duplicate Map");
        auto shape = layout(r, sub, nullptr);
        D3D11_RESOURCE_DIMENSION kind{};
        r->GetType(&kind);
        const bool full = type == D3D11_MAP_WRITE_DISCARD && kind == D3D11_RESOURCE_DIMENSION_BUFFER;
        resources.use(id, full ? Resources::Access::Discard :
                          type == D3D11_MAP_READ ? Resources::Access::Read : Resources::Access::Modify);
        if (type == D3D11_MAP_WRITE_NO_OVERWRITE) {
            // Legacy CMD1 ranges are safe only after this iteration discarded
            // the buffer. A previous repetition may still be using it.
            require(kind == D3D11_RESOURCE_DIMENSION_BUFFER && discarded.count(r),
                    "no-overwrite without a prior buffer discard");
        }
        frame.maps.emplace_back(std::make_unique<Mapping>(Mapping{r, sub, type, shape}));
        auto m = frame.maps.back().get();
        active.push_back(m);
        return [=](Context* c) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            // Only successful maps are in the stream. Wait for them even if
            // the original caller polled with DO_NOT_WAIT.
            require(SUCCEEDED(c->Map(r, sub, type, 0, &mapped)), "D3D11 replay Map failed");
            m->memory = mapped;
            if (!mapped.pData) {
                c->Unmap(r, sub);
                throw std::runtime_error("D3D11 replay Map returned null");
            }
        };
    }

    Action unmap() {
        UINT index = get<UINT>();
        require(index < active.size(), "unmatched Unmap");
        auto m = active[index];
        active.erase(active.begin() + index);
        if (m->type == D3D11_MAP_WRITE_DISCARD) discarded.insert(m->resource);
        UINT n = m->shape.size();
        uint8_t* data = nullptr;
        if (m->type == D3D11_MAP_WRITE_NO_OVERWRITE) {
            data = take(0);
            UINT end = 0;
            for (;;) {
                UINT offset = get<UINT>();
                if (offset == n) break;
                UINT count = get<UINT>();
                require(offset >= end && offset < n && count && count <= n - offset, "bad Unmap range");
                end = offset + count;
                take(count);
            }
        } else if (m->type != D3D11_MAP_READ) {
            require(get<UINT>() == n, "bad Unmap size");
            data = take(n);
        }
        return [=](Context* c) {
            auto& mem = m->memory;
            if (m->type == D3D11_MAP_WRITE_NO_OVERWRITE) {
                // All ranges were bounds checked on load.
                auto p = data;
                for (;;) {
                    UINT offset, count;
                    std::memcpy(&offset, p, sizeof(UINT)); p += sizeof(UINT);
                    if (offset == n) break;
                    std::memcpy(&count, p, sizeof(UINT)); p += sizeof(UINT);
                    std::memcpy(static_cast<uint8_t*>(mem.pData) + offset, p, count);
                    p += count;
                }
            } else if (data) m->shape.copy(data, mem.pData, mem.RowPitch, mem.DepthPitch, true);
            c->Unmap(m->resource, m->sub);
            mem = {};
        };
    }

    Action next() {
        auto code = get<Op>();
        operation = code;
        resourceSlot = 0;
        switch (code) {
#define SIMPLE(name, params, args, nullable) case Op::name: return simple(&Context::name, nullable);
            SIMPLE_CALLS(SIMPLE)
#undef SIMPLE
#define STAGE(p, type) \
        case Op::p##SetShader: { \
            auto shader = get<type*>(true); \
            return [=](Context* c) { c->p##SetShader(shader, nullptr, 0); }; \
        } \
        case Op::p##SetConstantBuffers: return bindings(&Context::p##SetConstantBuffers, cbSlots); \
        case Op::p##SetShaderResources: return bindings(&Context::p##SetShaderResources, srvSlots); \
        case Op::p##SetSamplers: return bindings(&Context::p##SetSamplers, samplerSlots);
            STAGES(STAGE)
#undef STAGE
        case Op::IASetVertexBuffers: {
            UINT s = get<UINT>(), n = get<UINT>();
            slots(s, n, vbSlots);
            auto b = array<Buffer*>(n, vbSlots);
            auto strides = array<UINT>(n, vbSlots);
            auto offsets = array<UINT>(n, vbSlots);
            return [=](Context* c) { c->IASetVertexBuffers(s, n, b.data(), strides.data(), offsets.data()); };
        }
        case Op::OMSetRenderTargets: {
            UINT n = get<UINT>();
            auto v = array<RTV*>(n, rtSlots);
            auto d = get<DSV*>(true);
            return [=](Context* c) { c->OMSetRenderTargets(n, v.data(), d); };
        }
        case Op::OMSetRenderTargetsAndUnorderedAccessViews: {
            UINT n = get<UINT>(), s = get<UINT>(), m = get<UINT>();
            auto v = array<RTV*>(n == keep ? 0 : n, rtSlots);
            auto d = n == keep ? nullptr : get<DSV*>(true);
            if (m != keep) slots(s, m, uavSlots);
            auto u = array<UAV*>(m == keep ? 0 : m, uavSlots);
            auto counts = array<UINT>(m != keep && present() ? m : 0, uavSlots);
            return [=](Context* c) {
                c->OMSetRenderTargetsAndUnorderedAccessViews(n, v.data(), d, s, m, u.data(),
                                                             counts.empty() ? nullptr : counts.data());
            };
        }
        case Op::CSSetUnorderedAccessViews: {
            UINT s = get<UINT>(), n = get<UINT>();
            slots(s, n, uavSlots);
            auto u = array<UAV*>(n, uavSlots);
            auto counts = array<UINT>(present() ? n : 0, uavSlots);
            return [=](Context* c) {
                c->CSSetUnorderedAccessViews(s, n, u.data(), counts.empty() ? nullptr : counts.data());
            };
        }
        case Op::OMSetBlendState: {
            auto state = get<ID3D11BlendState*>(true);
            UINT mask = get<UINT>();
            auto factors = array<FLOAT>(present() ? 4 : 0, 4);
            return [=](Context* c) { c->OMSetBlendState(state, factors.empty() ? nullptr : factors.data(), mask); };
        }
        case Op::SOSetTargets: {
            UINT n = get<UINT>();
            auto b = array<Buffer*>(n, soSlots);
            auto offsets = array<UINT>(n, soSlots);
            return [=](Context* c) { c->SOSetTargets(n, b.data(), offsets.data()); };
        }
        case Op::RSSetViewports: {
            UINT n = get<UINT>();
            auto v = array<D3D11_VIEWPORT>(n, rsSlots);
            return [=](Context* c) { c->RSSetViewports(n, v.data()); };
        }
        case Op::RSSetScissorRects: {
            UINT n = get<UINT>();
            auto r = array<D3D11_RECT>(n, rsSlots);
            return [=](Context* c) { c->RSSetScissorRects(n, r.data()); };
        }
        case Op::ClearRenderTargetView: return clear(&Context::ClearRenderTargetView);
        case Op::ClearUnorderedAccessViewFloat: return clear(&Context::ClearUnorderedAccessViewFloat);
        case Op::ClearUnorderedAccessViewUint: return clear(&Context::ClearUnorderedAccessViewUint);
        case Op::CopySubresourceRegion: {
            auto dst = get<Resource*>();
            UINT d = get<UINT>(), x = get<UINT>(), y = get<UINT>(), z = get<UINT>();
            auto src = get<Resource*>();
            UINT s = get<UINT>();
            auto region = box();
            return [=](Context* c) {
                c->CopySubresourceRegion(dst, d, x, y, z, src, s, region ? &*region : nullptr);
            };
        }
        case Op::UpdateSubresource: {
            auto dst = get<Resource*>();
            UINT sub = get<UINT>();
            auto region = box();
            auto shape = layout(dst, sub, region ? &*region : nullptr);
            require(get<UINT>() == shape.size(), "bad UpdateSubresource size");
            auto data = take(shape.size());
            return [=](Context* c) {
                c->UpdateSubresource(dst, sub, region ? &*region : nullptr, data,
                                     shape.rowBytes, shape.rowBytes * shape.rows);
            };
        }
        case Op::GetData: {
            auto q = get<ID3D11Asynchronous*>();
            UINT size = get<UINT>(), flags = get<UINT>();
            require(size <= 4096 && (!size || size == q->GetDataSize()), "bad GetData size");
            require(!(flags & ~D3D11_ASYNC_GETDATA_DONOTFLUSH), "bad GetData flags");
            // CPU polls of a previous frame have no producing End in this
            // stream. Their game-side decisions are already in the commands.
            // Still issue (and check) every poll of a query ended here.
            if (!ended.count(q)) return [](Context*) {};
            return [=](Context* c) {
                alignas(16) uint8_t data[4096];
                require(SUCCEEDED(c->GetData(q, size ? data : nullptr, size, flags)), "replay GetData failed");
            };
        }
        case Op::Map: return map();
        case Op::Unmap: return unmap();
        }
        throw std::runtime_error("unknown D3D11 command");
    }
};

std::unique_ptr<Capture> capture;
std::unique_ptr<Playback> playback;

// The immediate context has one command owner. Only COM lifetime and proxy
// lookup need synchronization with threads obtaining the same context.
class Proxy;
SRWLOCK proxyLock = SRWLOCK_INIT;
Proxy* proxies = nullptr;

class Proxy final : public Context {
    std::atomic<ULONG> refs{1};
    std::array<OpenMap, maxMaps> open;
    size_t openCount = 0;
    bool trackingLost = false;

    template<class F> void record(const char* method, F&& f) noexcept {
        if (!capture || capture->real != real || capture->failure) return;
        try {
            f(*capture);
        } catch (...) {
            capture->method = method;
            capture->failure = std::current_exception();
        }
    }

    void unsupported(const char* method) noexcept {
        record(method, [](Capture&) { throw std::runtime_error("unsupported D3D11 command"); });
    }

public:
    Context* const real;
    Proxy* next;
    explicit Proxy(Context* c) : real(c), next(proxies) {}

    void carry(Capture& frame) const {
        require(!trackingLost, "lost cross-frame Map tracking");
        for (size_t i = 0; i < openCount; ++i) {
            const auto& m = open[i];
            require(m.sub == 0 && m.dynamic(), "unsupported cross-frame Map mode");
            auto resource = query<Resource>(m.identity.Get());
            frame.mapped(m, 0, frame.resources.mappedBuffer(resource.Get()));
        }
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(ID3D11DeviceChild) || iid == __uuidof(Context)) {
            *out = static_cast<Context*>(this);
            AddRef();
            return S_OK;
        }
        // Never leak an unwrapped context via a newer interface or expose
        // engine-private interfaces whose clients expect the real COM object.
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        AcquireSRWLockExclusive(&proxyLock);
        ULONG n = --refs;
        if (!n) {
            auto p = &proxies;
            while (*p != this) p = &(*p)->next;
            *p = next;
        }
        ReleaseSRWLockExclusive(&proxyLock);
        if (!n) {
            real->Release();
            delete this;
        }
        return n;
    }

#define FORWARD(result, name, params, args) \
    result STDMETHODCALLTYPE name params override { return real->name args; }
    void STDMETHODCALLTYPE GetDevice(ID3D11Device** out) override {
        getContextDevice(real, out);
    }
    FORWARD(HRESULT, GetPrivateData, (REFGUID g, UINT* n, void* p), (g,n,p))
    FORWARD(HRESULT, SetPrivateData, (REFGUID g, UINT n, const void* p), (g,n,p))
    FORWARD(HRESULT, SetPrivateDataInterface, (REFGUID g, const IUnknown* p), (g,p))
    FORWARD(FLOAT, GetResourceMinLOD, (Resource* r), (r))
    FORWARD(void, IAGetInputLayout, (ID3D11InputLayout** l), (l))
    FORWARD(void, IAGetVertexBuffers, (UINT s, UINT n, Buffer** b, UINT* strides, UINT* offsets), (s,n,b,strides,offsets))
    FORWARD(void, IAGetIndexBuffer, (Buffer** b, DXGI_FORMAT* f, UINT* o), (b,f,o))
    FORWARD(void, IAGetPrimitiveTopology, (D3D11_PRIMITIVE_TOPOLOGY* t), (t))
    FORWARD(void, GetPredication, (ID3D11Predicate** p, BOOL* b), (p,b))
    FORWARD(void, OMGetRenderTargets, (UINT n, RTV** v, DSV** d), (n,v,d))
    FORWARD(void, OMGetRenderTargetsAndUnorderedAccessViews, (UINT n, RTV** v, DSV** d, UINT s, UINT m, UAV** u), (n,v,d,s,m,u))
    FORWARD(void, OMGetBlendState, (ID3D11BlendState** b, FLOAT* f, UINT* m), (b,f,m))
    FORWARD(void, OMGetDepthStencilState, (ID3D11DepthStencilState** d, UINT* r), (d,r))
    FORWARD(void, SOGetTargets, (UINT n, Buffer** b), (n,b))
    FORWARD(void, RSGetState, (ID3D11RasterizerState** r), (r))
    FORWARD(void, RSGetViewports, (UINT* n, D3D11_VIEWPORT* v), (n,v))
    FORWARD(void, RSGetScissorRects, (UINT* n, D3D11_RECT* r), (n,r))
    FORWARD(void, CSGetUnorderedAccessViews, (UINT s, UINT n, UAV** u), (s,n,u))
    FORWARD(D3D11_DEVICE_CONTEXT_TYPE, GetType, (), ())
    FORWARD(UINT, GetContextFlags, (), ())

#define RECORD(name, params, args) \
    void STDMETHODCALLTYPE name params override { \
        record(#name, [&](Capture& w) { w.name args; }); \
        real->name args; \
    }
#define SIMPLE(name, params, args, nullable) RECORD(name, params, args)
    SIMPLE_CALLS(SIMPLE)
    ARRAY_CALLS(RECORD)
#undef SIMPLE
#define STAGE(p, type) \
    RECORD(p##SetShader, (type* shader, Instance* const* i, UINT n), (shader,i,n)) \
    RECORD(p##SetConstantBuffers, (UINT s, UINT n, Buffer* const* b), (s,n,b)) \
    RECORD(p##SetShaderResources, (UINT s, UINT n, SRV* const* v), (s,n,v)) \
    RECORD(p##SetSamplers, (UINT s, UINT n, Sampler* const* a), (s,n,a)) \
    FORWARD(void, p##GetShader, (type** shader, Instance** i, UINT* n), (shader,i,n)) \
    FORWARD(void, p##GetConstantBuffers, (UINT s, UINT n, Buffer** b), (s,n,b)) \
    FORWARD(void, p##GetShaderResources, (UINT s, UINT n, SRV** v), (s,n,v)) \
    FORWARD(void, p##GetSamplers, (UINT s, UINT n, Sampler** a), (s,n,a))
    STAGES(STAGE)
#undef STAGE
#undef FORWARD
#undef RECORD
#undef SIMPLE_CALLS
#undef ARRAY_CALLS
#undef STAGES

    HRESULT STDMETHODCALLTYPE GetData(ID3D11Asynchronous* q, void* data, UINT size, UINT flags) override {
        record("GetData", [&](Capture& w) { w.GetData(q, data, size, flags); });
        return real->GetData(q, data, size, flags);
    }

    HRESULT STDMETHODCALLTYPE Map(Resource* r, UINT sub, D3D11_MAP type, UINT flags,
                                  D3D11_MAPPED_SUBRESOURCE* result) override {
        UINT id = 0;
        if (!(flags & D3D11_MAP_FLAG_DO_NOT_WAIT))
            record("Map", [&](Capture& w) { id = w.resources.id(r); });
        HRESULT hr = real->Map(r, sub, type, flags, result);
        if (SUCCEEDED(hr)) {
            ComPtr<IUnknown> identity;
            if (r && SUCCEEDED(r->QueryInterface(IID_PPV_ARGS(&identity))) && identity &&
                openCount < open.size()) {
                auto& m = open[openCount++];
                m = {std::move(identity), sub, type};
                record("Map", [&](Capture& w) {
                    require(result && result->pData, "null Map output");
                    w.mapped(m, flags, id);
                });
            } else {
                trackingLost = true;
                unsupported("Map");
            }
        } else if (hr != DXGI_ERROR_WAS_STILL_DRAWING || !(flags & D3D11_MAP_FLAG_DO_NOT_WAIT)) {
            record("Map", [](Capture&) { throw std::runtime_error("live Map failed"); });
        }
        return hr;
    }

    void STDMETHODCALLTYPE Unmap(Resource* r, UINT sub) override {
        ComPtr<IUnknown> identity;
        if (r) r->QueryInterface(IID_PPV_ARGS(&identity));
        real->Unmap(r, sub);
        record("Unmap", [&](Capture& w) { w.Unmap(identity.Get(), sub); });
        for (size_t i = 0; i < openCount; ++i) {
            if (open[i].identity.Get() == identity.Get() && open[i].sub == sub) {
                if (i != --openCount) open[i] = std::move(open[openCount]);
                open[openCount] = {};
                break;
            }
        }
    }

    void STDMETHODCALLTYPE ExecuteCommandList(ID3D11CommandList* list, BOOL restore) override {
        unsupported("ExecuteCommandList");
        real->ExecuteCommandList(list, restore);
    }

    HRESULT STDMETHODCALLTYPE FinishCommandList(BOOL restore, ID3D11CommandList** list) override {
        unsupported("FinishCommandList");
        return real->FinishCommandList(restore, list);
    }
};
} // namespace

ID3D11DeviceContext* wrapContext(ID3D11DeviceContext* real) {
    if (!real) return nullptr;
    AcquireSRWLockExclusive(&proxyLock);
    for (auto p = proxies; p; p = p->next) {
        if (p == real || p->real == real) {
            if (p != real) p->AddRef();
            ReleaseSRWLockExclusive(&proxyLock);
            if (p != real) real->Release();
            return p;
        }
    }
    auto p = new (std::nothrow) Proxy(real);
    if (p) proxies = p;
    ReleaseSRWLockExclusive(&proxyLock);
    if (!p) real->Release();
    return p;
}

void resetCommands() {
    capture.reset();
    playback.reset();
}

void startCommands(Resources& resources, Context* real) {
    resetCommands();
    require(real, "missing D3D11 capture context");
    auto frame = std::make_unique<Capture>(real, resources);
    {
        AcquireSRWLockShared(&proxyLock);
        struct Unlock { ~Unlock() { ReleaseSRWLockShared(&proxyLock); } } unlock;
        for (auto p = proxies; p; p = p->next)
            if (p->real == real) p->carry(*frame);
    }
    frame->initialState();
    frame->initialCalls = frame->calls;
    capture = std::move(frame);
}

void stopCommands(FILE* file) {
    auto frame = std::move(capture);
    require(bool(frame), "D3D11 capture was not armed");
    if (frame->failure) {
        try {
            std::rethrow_exception(frame->failure);
        } catch (const std::exception& e) {
            throw std::runtime_error(std::string(frame->method) + ": " + e.what());
        } catch (...) {
            throw std::runtime_error(frame->method);
        }
    }
    for (const auto& m : frame->maps)
        require(m.dynamic(), "non-dynamic Map outstanding at Present");
    require(frame->calls > frame->initialCalls, "no immediate-context commands captured");
    const uint32_t header[] = {magic, frame->calls, UINT(frame->bytes.size())};
    require(file && std::fwrite(header, sizeof(header), 1, file) == 1 &&
            std::fwrite(frame->bytes.data(), frame->bytes.size(), 1, file) == 1,
            "D3D11 command write failed");
}

void readCommands(Resources& resources, FILE* file) {
    resetCommands();
    uint32_t header[3];
    require(file && std::fread(header, sizeof(header), 1, file) == 1 && header[0] == magic &&
            header[1] && header[1] <= maxCalls && header[2] >= header[1] * sizeof(Op) &&
            header[2] <= maxBytes, "invalid D3D11 command header");
    auto frame = std::make_unique<Playback>();
    frame->bytes.resize(header[2]);
    require(std::fread(frame->bytes.data(), frame->bytes.size(), 1, file) == 1, "truncated D3D11 commands");
    Reader in{resources, *frame, {}, {}, {}};
    frame->actions.reserve(header[1]);
    for (UINT i = 0; i < header[1]; ++i) frame->actions.push_back(in.next());
    require(in.pos == frame->bytes.size() && in.active.empty(), "incomplete D3D11 command stream");
    playback = std::move(frame);
}

void playCommands(Context* real) {
    require(real && playback, "missing D3D11 playback context or frame");
    try {
        for (const auto& action : playback->actions) action(real);
    } catch (...) {
        for (auto& m : playback->maps) {
            if (m->memory.pData) {
                real->Unmap(m->resource, m->sub);
                m->memory = {};
            }
        }
        throw;
    }
}
