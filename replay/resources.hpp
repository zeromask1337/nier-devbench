#pragma once

#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <vector>

// Single immediate-context thread, one capture or playback per instance.
// Call id() before a command (including Map) first touches the object.
class Resources {
public:
    Resources(ID3D11Device* device, ID3D11DeviceContext* realImmediate,
              ID3D11Texture2D* backBuffer);
    ~Resources();

    static bool shader(ID3D11DeviceChild*, const void* code, SIZE_T length) noexcept;
    static bool layout(ID3D11InputLayout*, const D3D11_INPUT_ELEMENT_DESC*, UINT count,
                       const void* code, SIZE_T length) noexcept;

    // Do not issue a GPU copy while the game owns a dynamic buffer mapping.
    // Its complete first upload is supplied by the subsequent Unmap.
    uint32_t mappedBuffer(ID3D11Resource*);
    uint32_t id(IUnknown*);
    void write(FILE*) const;
    void read(FILE*);
    uint32_t omittedAttachments() const noexcept;

    // Decoder reports resource uses, including aliases through views.
    enum class Access { Read, Modify, Discard };
    void use(uint32_t id, Access);
    void prepareReplay();
    void restart();

    // Borrowed until destruction. Keep every queried interface alive, including
    // when a resource is used through both its concrete type and a base type.
    template<class T> T* get(uint32_t id) const {
        if (!id) return nullptr;
        if (id > objects_.size()) throw std::runtime_error("dangling D3D11 resource ID");
        auto& refs = objects_[id - 1];
        for (auto& ref : refs)
            if (ref.type == &__uuidof(T)) return static_cast<T*>(ref.ptr.Get());
        Microsoft::WRL::ComPtr<T> result;
        if (FAILED(refs.front().ptr.As(&result)) || !result)
            throw std::runtime_error("wrong D3D11 resource type");
        refs.push_back({&__uuidof(T), result});
        return result.Get();
    }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    struct Ref {
        const IID* type;
        Microsoft::WRL::ComPtr<IUnknown> ptr;
    };
    mutable std::vector<std::vector<Ref>> objects_;
};
