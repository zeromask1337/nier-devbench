// Compile against real SDK layouts. The Wine fixture uses only mock objects.
#define CINTERFACE
#include <d3d11.h>
#include <cstddef>
#include <type_traits>

static_assert(sizeof(void*) == 8 && sizeof(UINT) == 4 && sizeof(HRESULT) == 4);
static_assert(sizeof(D3D11_TEXTURE1D_DESC) == 32 && sizeof(D3D11_TEXTURE2D_DESC) == 44 &&
              sizeof(D3D11_TEXTURE3D_DESC) == 36);
static_assert(offsetof(D3D11_TEXTURE2D_DESC, SampleDesc) == 20 &&
              offsetof(D3D11_TEXTURE2D_DESC, MiscFlags) == 40);
static_assert(offsetof(ID3D11DeviceVtbl, CreateTexture1D) == 0x20 &&
              offsetof(ID3D11DeviceVtbl, CreateTexture2D) == 0x28 &&
              offsetof(ID3D11DeviceVtbl, CreateTexture3D) == 0x30);
static_assert(offsetof(ID3D11Texture1DVtbl, GetDesc) == 0x50 &&
              offsetof(ID3D11Texture2DVtbl, GetDesc) == 0x50 &&
              offsetof(ID3D11Texture3DVtbl, GetDesc) == 0x50);
static_assert(offsetof(ID3D11ViewVtbl, GetResource) == 0x38);
static_assert(offsetof(ID3D11DeviceContextVtbl, CopySubresourceRegion) == 0x170);
using CopyRegion = void (STDMETHODCALLTYPE *)(ID3D11DeviceContext*, ID3D11Resource*,
    UINT, UINT, UINT, UINT, ID3D11Resource*, UINT, const D3D11_BOX*);
static_assert(std::is_same_v<CopyRegion, decltype(ID3D11DeviceContextVtbl::CopySubresourceRegion)>);
static_assert(D3D11_RESOURCE_DIMENSION_TEXTURE1D == 2 && D3D11_RESOURCE_DIMENSION_TEXTURE2D == 3 &&
              D3D11_RESOURCE_DIMENSION_TEXTURE3D == 4);

#include <cassert>
#include <cstdint>
#include <cstring>

extern "C" {
extern uint8_t ndb_variables[4096];
int ndb_rt_setup(UINT, UINT, UINT, UINT);
int ndb_rt_create(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
int ndb_rt_dds(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
void ndb_rt_copy(uintptr_t, uintptr_t, UINT, UINT, UINT, UINT, uintptr_t, UINT, uintptr_t);
unsigned ndb_test_rt_snapshot();
}

namespace {
alignas(16) uint8_t storage[512 * 1024];
uintptr_t target[13], pair[2], textureTable[11], contextTable[47];
uintptr_t primary, resolve, context;
UINT dimension = D3D11_RESOURCE_DIMENSION_TEXTURE2D;
unsigned copies, creates, reads, loads;
UINT quality = 7;

void slot(unsigned offset, uintptr_t value) {
    std::memcpy(ndb_variables + offset, &value, sizeof(value));
}

int setup(UINT a, UINT b, UINT c, UINT d) {
    assert(a == 1 && b == 2 && c == 3 && d == 4);
    return 1;
}

int create(uintptr_t device, uintptr_t rt, uintptr_t srv, uintptr_t spec, uintptr_t name) {
    assert(device == 11 && rt == uintptr_t(target) && srv == 13 && spec == 14 && name == 15);
    target[12] = uintptr_t(pair);
    ++creates;
    SetLastError(142);
    return creates == 3 ? 0 : 1;
}

void desc(uintptr_t texture, D3D11_TEXTURE2D_DESC* d) {
    assert(texture == uintptr_t(&primary) || texture == uintptr_t(&resolve));
    ++reads;
    d->Width = 128;
    d->Height = 64;
    d->MipLevels = 1;
    d->ArraySize = 1;
    d->Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    d->SampleDesc.Count = texture == uintptr_t(&primary) ? 4 : 1;
    d->SampleDesc.Quality = quality;
    SetLastError(999);
}

int dds(uintptr_t device, uintptr_t out, uintptr_t srv, uintptr_t spec) {
    assert(device == 21 && srv == 23 && spec == uintptr_t(&dimension));
    *reinterpret_cast<uintptr_t*>(out) = uintptr_t(&resolve);
    return ++loads == 3 ? 0 : 1;
}

void copy(uintptr_t ctx, uintptr_t dst, UINT sub, UINT x, UINT y, UINT z, uintptr_t src, UINT index, uintptr_t box) {
    assert(ctx == uintptr_t(&context) && dst == 32 && sub == 33 && x == 34 && y == 35 && z == 36);
    assert(src == 37 && index == 38 && box == 39);
    ++copies;
}
}

void test_rt_callbacks() {
    // All vtable entries other than GetDesc and CopySubresourceRegion are
    // null, including AddRef / Release. A probe that uses one fails the test.
    textureTable[10] = uintptr_t(desc);
    primary = resolve = uintptr_t(textureTable);
    contextTable[46] = uintptr_t(copy);
    context = uintptr_t(contextTable);
    slot(4088, uintptr_t(storage));
    slot(8, uintptr_t(setup) - 0x774010);
    assert(ndb_rt_setup(1, 2, 3, 4) == 1);
    slot(8, uintptr_t(create) - 0x259580);
    pair[0] = pair[1] = uintptr_t(&primary);
    assert(ndb_rt_create(11, uintptr_t(target), 13, 14, 15) == 1);
    assert(GetLastError() == 142 && reads == 1);
    assert(ndb_test_rt_snapshot());
    pair[1] = uintptr_t(&resolve);
    assert(ndb_rt_create(11, uintptr_t(target), 13, 14, 15) == 1);
    assert(ndb_rt_create(11, uintptr_t(target), 13, 14, 15) == 0);
    assert(creates == 3 && reads == 3);
    slot(8, uintptr_t(dds) - 0x25bd90);
    uintptr_t out = 0;
    for (int i = 0; i < 3; ++i)
        assert(ndb_rt_dds(21, uintptr_t(&out), 23, uintptr_t(&dimension)) == (i < 2));
    assert(loads == 3 && reads == 5 && out == uintptr_t(&resolve));
    ndb_rt_copy(uintptr_t(&context), 32, 33, 34, 35, 36, 37, 38, 39);
    assert(copies == 1);
    // Overflow the append-only table and the bounded probe chain. Vary
    // quality alone so these distinct DDS descriptors share a hash.
    slot(8, uintptr_t(create) - 0x259580);
    pair[1] = pair[0];
    for (int i = 0; i < 1024; ++i)
        assert(ndb_rt_create(11, uintptr_t(target), 13, 14, 15) == 1);
    slot(8, uintptr_t(dds) - 0x25bd90);
    for (quality = 8; quality < 24; ++quality)
        assert(ndb_rt_dds(21, uintptr_t(&out), 23, uintptr_t(&dimension)) == 1);
    assert(ndb_test_rt_snapshot());
}
