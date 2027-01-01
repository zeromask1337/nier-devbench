#include "resources.hpp"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <functional>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace {
using Microsoft::WRL::ComPtr;
using Bytes = std::vector<uint8_t>;

// Win64 little-endian D3D11 descriptors. Version the codec order and payloads
// together. Object IDs are implicit, 1-based, with dependencies written first.
constexpr uint32_t magic = 0x31525344; // DSR1
constexpr UINT maxObjects = 131072, maxCode = 16u << 20;
constexpr size_t maxResource = 512u << 20;
constexpr uint64_t maxFrame = 4ull << 30;
constexpr GUID creationData = {0x3bdc50d0, 0x475e, 0x4382, {0xa8,0x13,0x59,0x98,0xef,0x1e,0x52,0xd6}};

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void check(HRESULT hr, const char* operation) {
    if (FAILED(hr)) {
        char error[128];
        std::snprintf(error, sizeof error, "D3D11 %s failed (0x%08lx)", operation, (unsigned long)hr);
        throw std::runtime_error(error);
    }
}

template<class T> ComPtr<T> query(IUnknown* obj) {
    ComPtr<T> result;
    if (obj) obj->QueryInterface(IID_PPV_ARGS(&result));
    return result;
}

void emit(FILE* file, const void* p, size_t n) {
    require(file && std::fwrite(p, 1, n, file) == n, "cannot write D3D11 resource stream");
}

void consume(FILE* file, void* p, size_t n) {
    require(file && std::fread(p, 1, n, file) == n, "truncated D3D11 resource stream");
}

template<class T> void append(Bytes& bytes, const T& value) {
    static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>);
    auto pos = bytes.size();
    bytes.resize(pos + sizeof value);
    std::memcpy(bytes.data() + pos, &value, sizeof value);
}

struct Cursor {
    const uint8_t* p;
    size_t left;
    template<class T> T take() {
        static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>);
        require(sizeof(T) <= left, "short D3D11 resource descriptor");
        T value;
        std::memcpy(&value, p, sizeof value);
        p += sizeof value;
        left -= sizeof value;
        return value;
    }
    void expect(size_t n) const {
        require(left == n, "incorrect D3D11 resource payload size");
    }
};

struct Element {
    char name[256];
    UINT index;
    DXGI_FORMAT format;
    UINT slot, offset;
    D3D11_INPUT_CLASSIFICATION classification;
    UINT step;
};

template<class T, class D> constexpr size_t maxRecord() {
    if constexpr (std::is_same_v<T, ID3D11InputLayout>)
        return maxCode + sizeof(UINT) + D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT * sizeof(Element);
    else if constexpr (std::is_void_v<D>)
        return maxCode;
    else if constexpr (std::is_base_of_v<ID3D11Resource, T>)
        return maxResource + sizeof(D) + (std::is_same_v<T, ID3D11Texture2D> ? sizeof(UINT) : 0);
    else if constexpr (std::is_base_of_v<ID3D11View, T>)
        return sizeof(D) + sizeof(uint32_t);
    else
        return sizeof(D);
}

struct Surface {
    UINT pitch, rows, depth;
    size_t bytes() const { return size_t(pitch) * rows * depth; }
};

// Derive the exact unpadded layout on both sides. Never persist mapped
// pointers, driver-dependent row padding, or a pitch supplied by the file.
Surface surface(DXGI_FORMAT f, UINT w, UINT h, UINT d) {
    if ((f >= DXGI_FORMAT_BC1_TYPELESS && f <= DXGI_FORMAT_BC5_SNORM) ||
        (f >= DXGI_FORMAT_BC6H_TYPELESS && f <= DXGI_FORMAT_BC7_UNORM_SRGB)) {
        bool small = f <= DXGI_FORMAT_BC1_UNORM_SRGB ||
                     (f >= DXGI_FORMAT_BC4_TYPELESS && f <= DXGI_FORMAT_BC4_SNORM);
        return {((w + 3) / 4) * (small ? 8u : 16u), (h + 3) / 4, d};
    }
    require(f > DXGI_FORMAT_UNKNOWN, "unknown D3D11 texture format");
    if (f <= DXGI_FORMAT_R32G32B32A32_SINT) return {w * 16, h, d};
    if (f <= DXGI_FORMAT_R32G32B32_SINT)    return {w * 12, h, d};
    if (f <= DXGI_FORMAT_X32_TYPELESS_G8X24_UINT) return {w * 8, h, d};
    if (f <= DXGI_FORMAT_X24_TYPELESS_G8_UINT) return {w * 4, h, d};
    if (f <= DXGI_FORMAT_R16_SINT) return {w * 2, h, d};
    if (f <= DXGI_FORMAT_A8_UNORM) return {w, h, d};
    if (f == DXGI_FORMAT_R1_UNORM) return {(w + 7) / 8, h, d};
    if (f == DXGI_FORMAT_R9G9B9E5_SHAREDEXP ||
        (f >= DXGI_FORMAT_B8G8R8A8_UNORM && f <= DXGI_FORMAT_B8G8R8X8_UNORM_SRGB))
        return {w * 4, h, d};
    if (f == DXGI_FORMAT_R8G8_B8G8_UNORM || f == DXGI_FORMAT_G8R8_G8B8_UNORM ||
        f == DXGI_FORMAT_YUY2) return {((w + 1) / 2) * 4, h, d};
    if (f == DXGI_FORMAT_B5G6R5_UNORM || f == DXGI_FORMAT_B5G5R5A1_UNORM ||
        f == DXGI_FORMAT_B4G4R4A4_UNORM) return {w * 2, h, d};
    throw std::runtime_error("unsupported D3D11 texture format " + std::to_string(UINT(f)));
}

struct Shape {
    std::vector<Surface> subs;
    size_t bytes = 0;
    UINT samples = 1;
    bool attachment = false;

    explicit Shape(const D3D11_BUFFER_DESC& desc) {
        require(desc.ByteWidth && desc.ByteWidth <= maxResource, "invalid D3D11 buffer size");
        bytes = desc.ByteWidth;
        subs.push_back({desc.ByteWidth, 1, 1});
    }

    template<class D> explicit Shape(const D& desc) {
        UINT w = desc.Width, h = 1, d = 1, layers = 1;
        if constexpr (!std::is_same_v<D, D3D11_TEXTURE1D_DESC>) h = desc.Height;
        if constexpr (std::is_same_v<D, D3D11_TEXTURE3D_DESC>) {
            d = desc.Depth;
            require(w <= 2048 && h <= 2048 && d <= 2048, "oversized D3D11 volume");
        } else {
            layers = desc.ArraySize;
        }
        if constexpr (std::is_same_v<D, D3D11_TEXTURE2D_DESC>) samples = desc.SampleDesc.Count;
        attachment = (desc.BindFlags & (D3D11_BIND_RENDER_TARGET | D3D11_BIND_DEPTH_STENCIL)) != 0;
        require(w && h && d && w <= 16384 && h <= 16384 && layers && layers <= 2048 &&
                desc.MipLevels && desc.MipLevels <= 15 &&
                ((w | h | d) >> (desc.MipLevels - 1)) &&
                samples && samples <= 32 && (samples == 1 || (attachment && desc.MipLevels == 1)),
                "invalid D3D11 texture dimensions or multisampling");
        for (UINT i = 0; i < layers * desc.MipLevels; ++i) {
            UINT mip = i % desc.MipLevels;
            auto sub = surface(desc.Format, (std::max)(w >> mip, 1u),
                               (std::max)(h >> mip, 1u), (std::max)(d >> mip, 1u));
            require(sub.bytes() <= maxResource - bytes, "oversized D3D11 texture");
            bytes += sub.bytes();
            subs.push_back(sub);
        }
    }
};

bool snapshot(ID3D11DeviceContext* ctx, ID3D11Resource* source, ID3D11Resource* staging,
              const Shape& shape, uint8_t* dst) {
    // A false in-game predicate would suppress our copy. Leave the game's
    // predicate, sense and reference count exactly as we found them.
    ComPtr<ID3D11Predicate> predicate;
    BOOL sense = FALSE;
    ctx->GetPredication(&predicate, &sense);
    if (predicate) ctx->SetPredication(nullptr, FALSE);
    ctx->CopyResource(staging, source);
    if (predicate) ctx->SetPredication(predicate.Get(), sense);
    UINT index = 0;
    for (auto sub : shape.subs) {
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(ctx->Map(staging, index, D3D11_MAP_READ, 0, &map))) return false;
        bool valid = map.pData && ((sub.rows == 1 && sub.depth == 1) || map.RowPitch >= sub.pitch) &&
                     (sub.depth == 1 || map.DepthPitch >= size_t(map.RowPitch) * sub.rows);
        if (valid) {
            for (UINT z = 0; z < sub.depth; ++z) {
                auto src = static_cast<const uint8_t*>(map.pData) + size_t(z) * map.DepthPitch;
                for (UINT y = 0; y < sub.rows; ++y) {
                    std::memcpy(dst, src + size_t(y) * map.RowPitch, sub.pitch);
                    dst += sub.pitch;
                }
            }
        }
        ctx->Unmap(staging, index++);
        if (!valid) return false;
    }
    return true;
}
} // namespace

bool Resources::shader(ID3D11DeviceChild* shader, const void* code, SIZE_T length) noexcept {
    return shader && code && length && length <= maxCode &&
           SUCCEEDED(shader->SetPrivateData(creationData, UINT(length), code));
}

bool Resources::layout(ID3D11InputLayout* layout, const D3D11_INPUT_ELEMENT_DESC* elements,
                       UINT count, const void* code, SIZE_T length) noexcept {
    if (!layout || (!elements && count) || count > D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT ||
        !code || !length || length > maxCode) return false;
    try {
        Bytes bytes;
        bytes.reserve(sizeof count + count * sizeof(Element) + length);
        append(bytes, count);
        for (UINT i = 0; i < count; ++i) {
            const auto& e = elements[i];
            Element entry{{}, e.SemanticIndex, e.Format, e.InputSlot, e.AlignedByteOffset,
                          e.InputSlotClass, e.InstanceDataStepRate};
            if (!e.SemanticName) return false;
            size_t n = 0;
            while (n < sizeof entry.name && e.SemanticName[n]) ++n;
            if (n == sizeof entry.name) return false;
            std::memcpy(entry.name, e.SemanticName, n);
            append(bytes, entry);
        }
        auto p = static_cast<const uint8_t*>(code);
        bytes.insert(bytes.end(), p, p + length);
        return SUCCEEDED(layout->SetPrivateData(creationData, UINT(bytes.size()), bytes.data()));
    } catch (...) {
        return false; // Never unwind through the device proxy.
    }
}

struct Resources::Impl {
    Resources& resources;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> back;
    ComPtr<IUnknown> backIdentity;
    bool usedBack = false, reading = false, mapped = false;
    uint32_t omitted = 0;
    uint64_t footprint = 0, streamBytes = 0;

    Impl(Resources& r, ID3D11Device* d, ID3D11DeviceContext* c, ID3D11Texture2D* b)
        : resources(r), device(d), context(c), back(b), backIdentity(query<IUnknown>(b)) {}

    // Hold canonical IUnknown references for the entire frame so a destroyed
    // object cannot have its address recycled as another ID.
    struct Record {
        ComPtr<IUnknown> identity;
        uint32_t kind;
        Bytes bytes;
    };
    std::unordered_map<IUnknown*, uint32_t> ids;
    std::vector<Record> records;

    // At decode time only. Views and their resources share a single entry.
    // Every restart submits the same restoration work, including warm-up.
    struct Use {
        uint32_t parent = 0;
        bool touched = false, modified = false, replaces = false, missing = false;
        std::function<void()> backup, restore;
    };
    std::vector<Use> uses;
    std::vector<std::function<void()>> resets;
    bool prepared = false;

    template<class T, class D, auto create>
    void track(T* obj, D desc, bool missing) {
        // The stream only supports an initial clamp of zero. It can change
        // later without modifying any texels, even on an immutable texture.
        if (desc.MiscFlags & D3D11_RESOURCE_MISC_RESOURCE_CLAMP)
            resets.push_back([this, obj] { context->SetResourceMinLOD(obj, 0.0f); });
        if (desc.Usage == D3D11_USAGE_IMMUTABLE) return;
        auto& use = uses.back();
        use.missing = missing;
        if (missing) return;
        // Only touched write destinations need a saved copy. Textures that
        // are merely sampled can constitute most of the capture.
        use.backup = [this, obj, desc, index = uses.size()-1]() mutable {
            Shape shape(desc);
            account(shape);
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.CPUAccessFlags = 0;
            desc.MiscFlags = 0;
            if constexpr (std::is_same_v<T, ID3D11Buffer>) {
                // Use a plain buffer of the same size, with a valid default
                // bind type that imposes no constant-buffer size limit.
                desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                desc.StructureByteStride = 0;
            } else {
                // Keep depth/stencil aspects for typed depth resources.
                desc.BindFlags &= D3D11_BIND_DEPTH_STENCIL;
            }
            ComPtr<T> saved;
            check((device.Get()->*create)(&desc, nullptr, saved.GetAddressOf()), "create frame restore source");
            require(saved.Get() && saved.Get() != obj, "invalid frame restore source");
            context->CopyResource(saved.Get(), obj);
            uses[index].restore = [this, obj, saved] { context->CopyResource(obj, saved.Get()); };
        };
    }

    // D3D11 cannot stage multisampled attachments. Seed an omitted target
    // with an explicit, deterministic clear. A full reference-image check
    // remains mandatory to detect dependence on earlier contents.
    template<class T, class D>
    void trackView(uint32_t parent, T* view, const D& desc) {
        uses.back().parent = parent;
        auto& use = uses.at(parent - 1);
        if (!use.missing || use.restore) return;
        if constexpr (std::is_same_v<T, ID3D11DepthStencilView>) {
            if (desc.Flags || (desc.ViewDimension != D3D11_DSV_DIMENSION_TEXTURE2DMS &&
                               desc.ViewDimension != D3D11_DSV_DIMENSION_TEXTURE2D)) return;
            UINT flags = D3D11_CLEAR_DEPTH;
            if (desc.Format == DXGI_FORMAT_D24_UNORM_S8_UINT || desc.Format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
                flags |= D3D11_CLEAR_STENCIL;
            use.restore = [this, view, flags] { context->ClearDepthStencilView(view, flags, 1.0f, 0); };
        } else if constexpr (std::is_same_v<T, ID3D11RenderTargetView>) {
            if (desc.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2DMS &&
                desc.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D) return;
            use.restore = [this, view] {
                const FLOAT black[4]{};
                context->ClearRenderTargetView(view, black);
            };
        }
    }

    void account(const Shape& shape) {
        footprint += shape.bytes * shape.samples;
        require(footprint <= maxFrame, "D3D11 frame exceeds resource memory limit");
    }

    template<class T, class D, auto create>
    void saveData(Record& record, T* obj, D desc) {
        require(device && context, "missing D3D11 readback context");
        if (desc.MiscFlags & D3D11_RESOURCE_MISC_RESOURCE_CLAMP)
            require(context->GetResourceMinLOD(obj) == 0.0f, "nonzero initial resource LOD clamp");
        Shape shape(desc);
        account(shape);
        auto& bytes = record.bytes;
        if constexpr (std::is_same_v<T, ID3D11Buffer>) {
            if (mapped) {
                require(desc.Usage == D3D11_USAGE_DYNAMIC, "cross-frame buffer is not dynamic");
                bytes.resize(bytes.size() + shape.bytes);
                return;
            }
        }
        if constexpr (std::is_same_v<T, ID3D11Texture2D>)
            append(bytes, UINT(record.identity.Get() == backIdentity.Get()));
        auto header = bytes.size();
        const bool mayOmit = shape.attachment && desc.Usage != D3D11_USAGE_IMMUTABLE;
        if (shape.samples == 1) {
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            desc.BindFlags = desc.MiscFlags = 0;
            if constexpr (std::is_same_v<T, ID3D11Buffer>) {
                desc.StructureByteStride = 0;
            } else {
                // Use a compatible typeless staging format for typed depth.
                switch (desc.Format) {
                case DXGI_FORMAT_D16_UNORM: desc.Format = DXGI_FORMAT_R16_TYPELESS; break;
                case DXGI_FORMAT_D32_FLOAT: desc.Format = DXGI_FORMAT_R32_TYPELESS; break;
                case DXGI_FORMAT_D24_UNORM_S8_UINT: desc.Format = DXGI_FORMAT_R24G8_TYPELESS; break;
                case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: desc.Format = DXGI_FORMAT_R32G8X24_TYPELESS; break;
                default: break;
                }
            }
            ComPtr<T> staging;
            auto hr = (device.Get()->*create)(&desc, nullptr, staging.GetAddressOf());
            if (SUCCEEDED(hr) && staging) {
                bytes.resize(header + shape.bytes);
                if (snapshot(context.Get(), obj, staging.Get(), shape, bytes.data() + header)) return;
                bytes.resize(header);
                bytes.shrink_to_fit();
            } else if (!mayOmit) {
                check(hr, "create staging resource");
            }
        }
        check(device->GetDeviceRemovedReason(), "readback device");
        require(mayOmit, "cannot capture D3D11 resource contents");
        ++omitted;
    }

    template<class T, class D, auto create>
    ComPtr<T> loadData(Cursor in, const D& desc) {
        Shape shape(desc);
        account(shape);
        bool isBack = false;
        if constexpr (std::is_same_v<T, ID3D11Texture2D>) {
            auto flag = in.take<UINT>();
            require(flag <= 1, "invalid back buffer flag");
            isBack = flag != 0;
        }

        std::vector<D3D11_SUBRESOURCE_DATA> data;
        if (in.left) {
            require(shape.samples == 1, "unexpected multisample initial data");
            in.expect(shape.bytes);
            data.reserve(shape.subs.size());
            for (auto sub : shape.subs) {
                data.push_back({in.p, sub.pitch, sub.pitch * sub.rows});
                in.p += sub.bytes();
            }
        } else {
            require(shape.attachment && desc.Usage != D3D11_USAGE_IMMUTABLE,
                    "missing required D3D11 resource contents");
            ++omitted;
        }

        if constexpr (std::is_same_v<T, ID3D11Texture2D>) {
            if (isBack) {
                require(!usedBack && back && context, "missing or duplicate D3D11 back buffer");
                D3D11_TEXTURE2D_DESC live{};
                back->GetDesc(&live);
                require(live.Width == desc.Width && live.Height == desc.Height &&
                        live.Format == desc.Format && live.MipLevels == desc.MipLevels &&
                        live.ArraySize == desc.ArraySize && live.SampleDesc.Count == desc.SampleDesc.Count &&
                        live.SampleDesc.Quality == desc.SampleDesc.Quality, "D3D11 back buffer mismatch");
                usedBack = true;
                for (UINT i = 0; i < data.size(); ++i)
                    context->UpdateSubresource(back.Get(), i, nullptr, data[i].pSysMem,
                                               data[i].SysMemPitch, data[i].SysMemSlicePitch);
                return back;
            }
        }

        ComPtr<T> obj;
        check((device.Get()->*create)(&desc, data.empty() ? nullptr : data.data(), obj.GetAddressOf()),
              "recreate resource");
        return obj;
    }

    static ComPtr<ID3D11InputLayout> loadLayout(ID3D11Device* device, Cursor in) {
        auto count = in.take<UINT>();
        constexpr UINT capacity = D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT;
        require(count <= capacity, "oversized D3D11 input layout");
        Element entries[capacity];
        D3D11_INPUT_ELEMENT_DESC desc[capacity];
        for (UINT i = 0; i < count; ++i) {
            auto& e = entries[i];
            e = in.take<Element>();
            require(std::memchr(e.name, 0, sizeof e.name), "unterminated D3D11 semantic name");
            desc[i] = {e.name, e.index, e.format, e.slot, e.offset, e.classification, e.step};
        }
        require(in.left && in.left <= maxCode, "invalid D3D11 input signature size");
        ComPtr<ID3D11InputLayout> layout;
        check(device->CreateInputLayout(desc, count, in.p, in.left, &layout), "recreate input layout");
        return layout;
    }

    template<class T, class D, auto create>
    bool save(Record& record) {
        auto obj = query<T>(record.identity.Get());
        if (!obj) return false;
        auto& bytes = record.bytes;
        if constexpr (std::is_void_v<D>) {
            UINT size = 0;
            auto hr = obj->GetPrivateData(creationData, &size, nullptr);
            if (hr != DXGI_ERROR_MORE_DATA) check(hr, "find shader/layout creation data");
            require(size && size <= maxRecord<T, D>(),
                    "invalid D3D11 shader or layout size");
            bytes.resize(size);
            check(obj->GetPrivateData(creationData, &size, bytes.data()), "read shader/layout creation data");
            require(size == bytes.size(), "D3D11 private data size changed");
        } else {
            D desc{};
            obj->GetDesc(&desc);
            append(bytes, desc);
            if constexpr (std::is_base_of_v<ID3D11Resource, T>) {
                saveData<T, D, create>(record, obj.Get(), desc);
            } else if constexpr (std::is_base_of_v<ID3D11View, T>) {
                ComPtr<ID3D11Resource> target;
                obj->GetResource(&target);
                require(target.Get(), "missing D3D11 view target");
                append(bytes, resources.id(target.Get()));
            }
        }
        return true;
    }

    template<class T, class D, auto create>
    Ref load(Cursor in) {
        ComPtr<T> obj;
        if constexpr (std::is_same_v<T, ID3D11InputLayout>) {
            obj = loadLayout(device.Get(), in);
        } else if constexpr (std::is_void_v<D>) {
            require(in.left && in.left <= maxCode, "invalid D3D11 shader size");
            check((device.Get()->*create)(in.p, in.left, nullptr, obj.GetAddressOf()), "recreate shader");
        } else {
            D desc = in.take<D>();
            if constexpr (std::is_base_of_v<ID3D11Resource, T>) {
                auto before = omitted;
                obj = loadData<T, D, create>(in, desc);
                if (omitted != before) {
                    if constexpr (std::is_same_v<T, ID3D11Texture2D>) {
                        require(desc.ArraySize == 1 && desc.MipLevels == 1, "cannot seed omitted attachment array or mips");
                    } else throw std::runtime_error("cannot seed omitted non-2D attachment");
                }
                track<T, D, create>(obj.Get(), desc, omitted != before);
            } else if constexpr (std::is_base_of_v<ID3D11View, T>) {
                auto parent = in.take<uint32_t>();
                auto target = resources.get<ID3D11Resource>(parent);
                require(target, "null D3D11 view target");
                in.expect(0);
                check((device.Get()->*create)(target, &desc, obj.GetAddressOf()), "recreate view");
                trackView(parent, obj.Get(), desc);
            } else {
                in.expect(0);
                check((device.Get()->*create)(&desc, obj.GetAddressOf()), "recreate state/query");
            }
        }
        require(obj.Get(), "D3D11 returned null object");
        return {&__uuidof(T), std::move(obj)};
    }

    struct Codec {
        bool (Impl::*save)(Record&);
        Ref (Impl::*load)(Cursor);
        size_t limit;
    };
    static const Codec codecs[];
};

// Each entry pairs a pointer-free GetDesc type with its creator. Bytecode and
// layouts use the private creation data above. Predicate must precede Query.
#define CODEC(Type, Desc) { &Impl::save<ID3D11##Type, Desc, &ID3D11Device::Create##Type>, \
                            &Impl::load<ID3D11##Type, Desc, &ID3D11Device::Create##Type>, \
                            maxRecord<ID3D11##Type, Desc>() }
const Resources::Impl::Codec Resources::Impl::codecs[] = {
    CODEC(Buffer, D3D11_BUFFER_DESC),
    CODEC(Texture1D, D3D11_TEXTURE1D_DESC),
    CODEC(Texture2D, D3D11_TEXTURE2D_DESC),
    CODEC(Texture3D, D3D11_TEXTURE3D_DESC),
    CODEC(ShaderResourceView, D3D11_SHADER_RESOURCE_VIEW_DESC),
    CODEC(RenderTargetView, D3D11_RENDER_TARGET_VIEW_DESC),
    CODEC(DepthStencilView, D3D11_DEPTH_STENCIL_VIEW_DESC),
    CODEC(UnorderedAccessView, D3D11_UNORDERED_ACCESS_VIEW_DESC),
    CODEC(SamplerState, D3D11_SAMPLER_DESC),
    CODEC(BlendState, D3D11_BLEND_DESC),
    CODEC(DepthStencilState, D3D11_DEPTH_STENCIL_DESC),
    CODEC(RasterizerState, D3D11_RASTERIZER_DESC),
    CODEC(VertexShader, void),
    CODEC(PixelShader, void),
    CODEC(GeometryShader, void),
    CODEC(HullShader, void),
    CODEC(DomainShader, void),
    CODEC(ComputeShader, void),
    CODEC(InputLayout, void),
    CODEC(Predicate, D3D11_QUERY_DESC),
    CODEC(Query, D3D11_QUERY_DESC),
    CODEC(Counter, D3D11_COUNTER_DESC),
};
#undef CODEC

Resources::Resources(ID3D11Device* d, ID3D11DeviceContext* c, ID3D11Texture2D* b)
    : impl_(std::make_unique<Impl>(*this, d, c, b)) {}
Resources::~Resources() = default;
uint32_t Resources::omittedAttachments() const noexcept { return impl_->omitted; }

uint32_t Resources::mappedBuffer(ID3D11Resource* resource) {
    require(query<ID3D11Buffer>(resource).Get(), "cross-frame map is not a buffer");
    struct Reset { bool& flag; ~Reset() { flag = false; } } reset{impl_->mapped};
    impl_->mapped = true;
    return id(resource);
}

uint32_t Resources::id(IUnknown* ptr) {
    if (!ptr) return 0;
    auto& r = *impl_;
    require(!r.reading, "cannot record into a playback resource table");
    auto identity = query<IUnknown>(ptr);
    require(identity.Get(), "D3D11 object has no COM identity");
    auto found = r.ids.find(identity.Get());
    if (found != r.ids.end()) return found->second;

    Impl::Record record{std::move(identity), 0, {}};
    for (auto& codec : Impl::codecs) {
        if ((r.*codec.save)(record)) {
            require(r.records.size() < maxObjects, "too many D3D11 objects");
            r.streamBytes += record.bytes.size();
            require(r.streamBytes <= maxFrame, "D3D11 resources exceed stream limit");
            const auto next = uint32_t(r.records.size() + 1);
            r.records.push_back(std::move(record));
            r.ids.emplace(r.records.back().identity.Get(), next);
            return next;
        }
        ++record.kind;
    }
    throw std::runtime_error("unsupported D3D11 object");
}

void Resources::write(FILE* file) const {
    require(!impl_->reading, "cannot write a playback resource table");
    uint32_t header[] = {magic, uint32_t(impl_->records.size())};
    emit(file, header, sizeof header);
    for (const auto& record : impl_->records) {
        uint32_t meta[] = {record.kind, uint32_t(record.bytes.size())};
        emit(file, meta, sizeof meta);
        emit(file, record.bytes.data(), record.bytes.size());
    }
}

void Resources::read(FILE* file) {
    auto& r = *impl_;
    require(!r.reading && r.records.empty(), "D3D11 resource table already used");
    r.reading = true;
    uint32_t header[2];
    consume(file, header, sizeof header);
    require(header[0] == magic && header[1] <= maxObjects, "invalid D3D11 resource header");
    try {
        for (uint32_t i = 0; i < header[1]; ++i) {
            uint32_t meta[2];
            consume(file, meta, sizeof meta);
            const auto kind = meta[0], size = meta[1];
            r.streamBytes += size;
            require(kind < std::size(Impl::codecs) && size && size <= Impl::codecs[kind].limit &&
                    r.streamBytes <= maxFrame, "invalid D3D11 resource record");
            std::unique_ptr<uint8_t[]> bytes(new uint8_t[size]);
            consume(file, bytes.get(), size);
            require(r.device.Get(), "missing D3D11 playback device");
            r.uses.emplace_back();
            auto ref = (r.*Impl::codecs[kind].load)({bytes.get(), size});
            objects_.push_back({std::move(ref)});
        }
    } catch (const std::bad_alloc&) {
        objects_.clear();
        throw std::runtime_error("out of memory reading D3D11 resource stream");
    } catch (...) {
        objects_.clear();
        throw;
    }
}

void Resources::use(uint32_t id, Access access) {
    if (!id) return;
    auto& r = *impl_;
    require(!r.prepared && id <= r.uses.size(), "invalid resource use");
    const auto parent = r.uses[id - 1].parent;
    auto& use = r.uses[(parent ? parent : id) - 1];
    if (!use.touched) use.replaces = access == Access::Discard;
    use.touched = true;
    use.modified |= access != Access::Read;
}

void Resources::prepareReplay() {
    auto& r = *impl_;
    require(r.reading && !r.prepared && r.context, "invalid replay reset state");
    r.prepared = true;
    r.context->ClearState();
    for (auto& use : r.uses) {
        if (!use.touched || use.replaces || (!use.modified && !use.missing)) continue;
        if (use.backup) use.backup();
        require(bool(use.restore), "cannot restore a modified or omitted resource");
        r.resets.push_back(std::move(use.restore));
    }
    r.uses.clear();
}

void Resources::restart() {
    auto& r = *impl_;
    require(r.prepared, "missing replay reset state");
    r.context->ClearState();
    for (const auto& reset : r.resets) reset();
}
