#define CINTERFACE
#include <dxgi1_6.h>
#include <d3d11_4.h>
#include <cassert>
#include <cstdint>
#include <vector>

using Device = ID3D11Device;
using Ctx = ID3D11DeviceContext;
using Texture = ID3D11Texture2D;
using Chain = IDXGISwapChain3;
using Factory = IDXGIFactory7;
using Adapter = IDXGIAdapter4;
using Dxgi = IDXGIDevice4;
using Pred = ID3D11Predicate;
template<typename T> ULONG refs = 0;
template<typename T> ULONG add(T*) { return ++refs<T>; }
template<typename T> ULONG drop(T*) { assert(refs<T>); return --refs<T>; }
template<class... Ts> void noop(Ts...) {}
template<class T> HRESULT give(T* p, void** out) { *out = p; add(p); return S_OK; }
template<class T, class I> HRESULT give(T* p, I** out) { return give(p, reinterpret_cast<void**>(out)); }
template<class T, class V>
void init(V& table) { table.AddRef = add; table.Release = drop; }

ID3D11PredicateVtbl pv{};
Pred cond{&pv};
ID3D11DeviceVtbl dv{};
ID3D11DeviceContextVtbl cv{};
ID3D11Texture2DVtbl tv{};
IDXGISwapChain3Vtbl sv{};
IDXGIFactory7Vtbl fv{};
IDXGIAdapter4Vtbl av{};
IDXGIDevice4Vtbl xv{};
Device device{&dv};
Ctx context{&cv};
Texture back{&tv}, stage{&tv};
Chain chain{&sv};
Factory factory{&fv};
Adapter adapter{&av};
Dxgi dxgi{&xv};
unsigned presents, presents1, tests, colors, mapped, unmapped, pitch, creates, immediateGets;
bool badChain, nullMap, rejectColor, noDevice, activePred, expectPred, playback;
BOOL predValue;
unsigned switches, playbackPresents;
void noChain() {
    assert(!refs<Chain> && !refs<Texture>);
}
void noLeaks() {
    assert(!refs<Pred> && !refs<Device> && !refs<Ctx> && !refs<Texture> && !refs<Chain> && !refs<Factory> && !refs<Adapter> && !refs<Dxgi>);
}
HRESULT createMock(IDXGIAdapter* a, IDXGISwapChain** s, Device** d, Ctx** c) {
    assert(!a || a == reinterpret_cast<IDXGIAdapter*>(&adapter));
    if (s) give(&chain,s);
    if (d && !noDevice) give(&device,d);
    if (c) give(&context,c);
    return S_OK;
}
HRESULT createFactoryMock(REFIID iid, void** out) {
    assert(iid == IID_IDXGIFactory || iid == IID_IDXGIFactory7);
    return give(&factory, out);
}
template<class T> HRESULT giveChain(IUnknown* d, T** s) {
    assert(d == reinterpret_cast<IUnknown*>(&device));
    ++creates;
    give(&chain, s);
    return badChain ? E_FAIL : S_OK;
}
void setup() {
    init<Pred>(pv); init<Device>(dv); init<Ctx>(cv); init<Texture>(tv); init<Chain>(sv);
    init<Factory>(fv); init<Adapter>(av); init<Dxgi>(xv);
    dv.QueryInterface = [](Device* self, REFIID iid, void** out) -> HRESULT {
        *out = nullptr;
        if (iid == IID_ID3D11Device || iid == IID_IUnknown || iid == IID_ID3D11Device1)
            return give(self, out);
        if (iid == IID_IDXGIDevice || iid == IID_IDXGIDevice1 || iid == IID_IDXGIDevice2 ||
            iid == IID_IDXGIDevice3 || iid == IID_IDXGIDevice4) return give(&dxgi, out);
        return E_NOINTERFACE;
    };
    dv.GetImmediateContext = [](Device*, Ctx** out) { ++immediateGets; give(&context, out); };
    dv.GetFeatureLevel = [](Device*) { return D3D_FEATURE_LEVEL_11_0; };
    dv.CreateTexture2D = [](Device*, const D3D11_TEXTURE2D_DESC* d, const D3D11_SUBRESOURCE_DATA*, Texture** out) {
        assert(d->Usage == D3D11_USAGE_STAGING && !d->BindFlags && !d->MiscFlags);
        return give(&stage,out);
    };
    xv.GetAdapter = [](Dxgi*, IDXGIAdapter** out) { return give(&adapter, out); };
    xv.GetParent = [](Dxgi*, REFIID, void** out) { return give(&adapter, out); };
    fv.QueryInterface = [](Factory* f, REFIID, void** out) { return give(f,out); };
    fv.EnumAdapters = [](Factory*, UINT, IDXGIAdapter** a) { return give(&adapter,a); };
    fv.EnumAdapters1 = [](Factory*, UINT, IDXGIAdapter1** a) { return give(&adapter,a); };
    fv.CreateSwapChain = [](Factory*, IUnknown* d, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain** s) { return giveChain(d,s); };
    fv.CreateSwapChainForHwnd = [](Factory*, IUnknown* d, HWND, const DXGI_SWAP_CHAIN_DESC1* desc,
            const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1** s) {
        if (playback) {
            assert(desc && desc->BufferUsage == DXGI_USAGE_RENDER_TARGET_OUTPUT && desc->SampleDesc.Count == 1);
            assert(desc->Width == 2560 && desc->Height == 1440 && desc->SwapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD);
        }
        return giveChain(d,s);
    };
    fv.CreateSwapChainForComposition = [](Factory*, IUnknown* d, const DXGI_SWAP_CHAIN_DESC1*,
            IDXGIOutput*, IDXGISwapChain1** s) { return giveChain(d,s); };
    fv.CreateSwapChainForCoreWindow = [](Factory*, IUnknown* d, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*,
            IDXGIOutput*, IDXGISwapChain1** s) { return giveChain(d,s); };
    av.QueryInterface = [](Adapter* a, REFIID, void** out) { return give(a,out); };
    av.GetParent = [](Adapter*, REFIID, void** out) { return give(&factory,out); };
    sv.QueryInterface = [](Chain* s, REFIID iid, void** out) -> HRESULT {
        if (iid == IID_IDXGISwapChain4 || (rejectColor && iid == IID_IDXGISwapChain3)) {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        return give(s,out);
    };
    sv.Release = [](Chain* s) {
        if (playback && refs<Chain> == 1) assert(refs<Texture> == 0);
        return drop(s);
    };
    sv.ResizeBuffers = [](Chain*, UINT, UINT, UINT, DXGI_FORMAT, UINT) -> HRESULT {
        assert(!refs<Texture>);
        return S_OK;
    };
    sv.GetBuffer = [](Chain*, UINT, REFIID, void** out) { return give(&back,out); };
    sv.GetParent = [](Chain*, REFIID, void** out) { return give(&factory,out); };
    sv.Present = [](Chain*, UINT, UINT f) -> HRESULT { ++presents; if (playback) ++playbackPresents; tests += !!(f & DXGI_PRESENT_TEST); return S_OK; };
    sv.Present1 = [](Chain*, UINT, UINT f, const DXGI_PRESENT_PARAMETERS*) -> HRESULT {
        ++presents1; tests += !!(f & DXGI_PRESENT_TEST); return S_OK;
    };
    sv.SetColorSpace1 = [](Chain*, DXGI_COLOR_SPACE_TYPE) -> HRESULT { ++colors; return S_OK; };
    tv.GetDesc = [](Texture*, D3D11_TEXTURE2D_DESC* d) {
        *d = {2560,1440,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET,0,0};
    };
    tv.QueryInterface = [](Texture* t, REFIID, void** out) { return give(t, out); };
    cv.GetDevice = [](Ctx*, Device** out) { give(&device, out); };
    cv.ClearState = noop; cv.Flush = noop; cv.Draw = noop;
    cv.GetPredication = [](Ctx*, Pred** p, BOOL* value) {
        if (activePred) give(&cond, p);
        else *p = nullptr;
        *value = predValue;
    };
    cv.SetPredication = [](Ctx*, Pred* p, BOOL value) {
        if (p) assert(p == &cond && value == predValue);
        else assert(!value);
        activePred = !!p;
        ++switches;
    };
    cv.SOGetTargets = noop;
    cv.IAGetInputLayout = noop; cv.IAGetVertexBuffers = noop; cv.IAGetIndexBuffer = noop; cv.IAGetPrimitiveTopology = noop;
    cv.RSGetState = noop; cv.RSGetViewports = noop; cv.RSGetScissorRects = noop;
    cv.OMGetRenderTargets = noop; cv.OMGetRenderTargetsAndUnorderedAccessViews = noop;
    cv.OMGetBlendState = noop; cv.OMGetDepthStencilState = noop; cv.CSGetUnorderedAccessViews = noop;
#define STAGE(X) cv.X##GetShader = noop; cv.X##GetShaderResources = noop; cv.X##GetSamplers = noop; cv.X##GetConstantBuffers = noop;
    STAGE(VS) STAGE(PS) STAGE(HS) STAGE(DS) STAGE(GS) STAGE(CS)
#undef STAGE
    cv.CopyResource = [](Ctx*, ID3D11Resource*, ID3D11Resource*) { assert(!activePred); };
    cv.IASetInputLayout = noop; cv.IASetVertexBuffers = noop; cv.IASetIndexBuffer = noop; cv.IASetPrimitiveTopology = noop;
    cv.RSSetState = noop; cv.RSSetViewports = noop; cv.RSSetScissorRects = noop;
    cv.OMSetRenderTargets = noop; cv.OMSetBlendState = noop; cv.OMSetDepthStencilState = noop;
    cv.VSSetShader = noop; cv.PSSetShader = noop; cv.HSSetShader = noop; cv.DSSetShader = noop; cv.GSSetShader = noop; cv.CSSetShader = noop;
    cv.Map = [](Ctx*, ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE* m) -> HRESULT {
        assert(activePred == expectPred);
        static std::vector<uint32_t> pixels(2600*1440,0x90402010);
        *m = {nullMap ? nullptr : pixels.data(), pitch, 0};
        ++mapped;
        return S_OK;
    };
    cv.Unmap = [](Ctx*, ID3D11Resource*, UINT) { ++unmapped; };
    pitch = 2600*4;
}
