// Only wrap the public interfaces used on the game side. The underlying
// renderer still needs its own device, adapter and private interop interfaces.
template<class T>
ComPtr<T> query(IUnknown* object) {
    ComPtr<T> result;
    if (object && FAILED(object->QueryInterface(IID_PPV_ARGS(&result)))) result.Reset();
    return result;
}

// Renderer-private interfaces are opaque to the recorder. Preserve the
// runtime's answer and keep any failed query from publishing an output.
HRESULT interop(IUnknown* real, REFIID iid, void** out) noexcept {
    return boundary([&] {
        ComPtr<IUnknown> native;
        HRESULT hr = real->QueryInterface(iid, reinterpret_cast<void**>(native.GetAddressOf()));
        if (SUCCEEDED(hr)) *out = native.Detach();
        return hr;
    });
}

template<class T>
HRESULT expose(T* object, void** out) {
    *out = object;
    if (!object) return E_NOINTERFACE;
    object->AddRef();
    return S_OK;
}

template<class T, class... Args>
ComPtr<T> makeProxy(Args&&... args) {
    ComPtr<T> result;
    result.Attach(new T(std::forward<Args>(args)...));
    return result;
}

// Take the wrapper reference and unlink the last reference under the same
// lock. Construction and destruction can re-enter DXGI and run outside it.
template<class T>
class Live {
    inline static SRWLOCK lock = SRWLOCK_INIT;
    inline static T* head = nullptr;
    T* next = nullptr;
    std::atomic<ULONG> refs{1};
protected:
    ULONG retain() { return ++refs; }
    ULONG release() {
        AcquireSRWLockExclusive(&lock);
        ULONG count = --refs;
        if (!count) {
            T** link = &head;
            while (*link && *link != static_cast<T*>(this)) link = &(*link)->next;
            if (*link) *link = next;
        }
        ReleaseSRWLockExclusive(&lock);
        if (!count) delete static_cast<T*>(this);
        return count;
    }
public:
    // The optional candidate is fully initialized, but not yet published.
    static ComPtr<T> find(IUnknown* object, ComPtr<T> candidate = {}) {
        if (!object) return {};
        AcquireSRWLockExclusive(&lock);
        auto p = head;
        while (p && !p->matches(object)) p = p->next;
        if (!p && candidate) {
            p = candidate.Get();
            p->next = head;
            head = p;
        }
        ComPtr<T> result(p);
        ReleaseSRWLockExclusive(&lock);
        return result;
    }
};

template<class Interface, class Real, class Derived>
struct Wrapper : Interface, Live<Derived> {
    ComPtr<Real> real;
    explicit Wrapper(Real* object) : real(object) {}
    ULONG STDMETHODCALLTYPE AddRef() override { return this->retain(); }
    ULONG STDMETHODCALLTYPE Release() override { return this->release(); }
    bool matches(IUnknown* object) const {
        return object == static_cast<const Interface*>(this) || object == real.Get();
    }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID key, UINT size, const void* data) override {
        return real->SetPrivateData(key, size, data);
    }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID key, const IUnknown* data) override {
        return real->SetPrivateDataInterface(key, data);
    }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID key, UINT* size, void* data) override {
        return real->GetPrivateData(key, size, data);
    }
};

class Device final : public ID3D11Device, public IDXGIDevice4, public Live<Device> {
public:
    ComPtr<ID3D11Device> real;
    ComPtr<ID3D11DeviceContext> immediate;
private:
    ComPtr<ID3D11DeviceContext> retainedContext;
    ComPtr<IDXGIDevice> dxgi{query<IDXGIDevice>(real.Get())};
    ComPtr<IDXGIDevice1> dxgi1{query<IDXGIDevice1>(real.Get())};
    ComPtr<IDXGIDevice2> dxgi2{query<IDXGIDevice2>(real.Get())};
    ComPtr<IDXGIDevice3> dxgi3{query<IDXGIDevice3>(real.Get())};
    ComPtr<IDXGIDevice4> dxgi4{query<IDXGIDevice4>(real.Get())};
public:
    Device(ID3D11Device* device, ID3D11DeviceContext* context)
        : real(device), immediate(context) {
        context->AddRef(); // wrapContext consumes this reference, including on OOM.
        retainedContext.Attach(wrapContext(context));
        if (!retainedContext) throw std::bad_alloc();
    }

    bool matches(IUnknown* object) const {
        return object == static_cast<const ID3D11Device*>(this) ||
               object == static_cast<const IDXGIDevice*>(this) ||
               object == real.Get() || object == dxgi.Get();
    }
    static ComPtr<Device> wrap(ID3D11Device* device, ID3D11DeviceContext* context) {
        if (auto existing = find(device)) return existing;
        if (!device || !context) throw std::runtime_error("missing immediate device or context");
        return find(device, makeProxy<Device>(device, context));
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return retain(); }
    ULONG STDMETHODCALLTYPE Release() override { return release(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(ID3D11Device))
            return expose(static_cast<ID3D11Device*>(this), out);
        auto alias = static_cast<IDXGIDevice4*>(this);
        if (iid == __uuidof(IDXGIObject) || iid == __uuidof(IDXGIDevice))
            return expose(dxgi ? alias : nullptr, out);
        if (iid == __uuidof(IDXGIDevice1)) return expose(dxgi1 ? alias : nullptr, out);
        if (iid == __uuidof(IDXGIDevice2)) return expose(dxgi2 ? alias : nullptr, out);
        if (iid == __uuidof(IDXGIDevice3)) return expose(dxgi3 ? alias : nullptr, out);
        if (iid == __uuidof(IDXGIDevice4)) return expose(dxgi4 ? alias : nullptr, out);
        // The command proxy implements exactly the D3D11 immediate context.
        // A newer D3D device would hand out an unrecorded GetImmediateContextN.
        if (iid == __uuidof(ID3D11Device1) || iid == __uuidof(ID3D11Device2) ||
            iid == __uuidof(ID3D11Device3) || iid == __uuidof(ID3D11Device4) ||
            iid == __uuidof(ID3D11Device5)) return E_NOINTERFACE;
        return interop(real.Get(), iid, out);
    }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID iid, void** parent) override;
    HRESULT STDMETHODCALLTYPE GetAdapter(IDXGIAdapter** adapter) override;
    HRESULT STDMETHODCALLTYPE CreateSurface(const DXGI_SURFACE_DESC* desc, UINT count, DXGI_USAGE usage,
            const DXGI_SHARED_RESOURCE* shared, IDXGISurface** surfaces) override {
        return dxgi->CreateSurface(desc, count, usage, shared, surfaces);
    }
    HRESULT STDMETHODCALLTYPE QueryResourceResidency(IUnknown* const* resources,
            DXGI_RESIDENCY* residency, UINT count) override {
        return dxgi->QueryResourceResidency(resources, residency, count);
    }
    HRESULT STDMETHODCALLTYPE SetGPUThreadPriority(INT priority) override {
        return dxgi->SetGPUThreadPriority(priority);
    }
    HRESULT STDMETHODCALLTYPE GetGPUThreadPriority(INT* priority) override {
        return dxgi->GetGPUThreadPriority(priority);
    }
    HRESULT STDMETHODCALLTYPE SetMaximumFrameLatency(UINT latency) override {
        return dxgi1->SetMaximumFrameLatency(latency);
    }
    HRESULT STDMETHODCALLTYPE GetMaximumFrameLatency(UINT* latency) override {
        return dxgi1->GetMaximumFrameLatency(latency);
    }
    HRESULT STDMETHODCALLTYPE OfferResources(UINT count, IDXGIResource* const* resources,
                                             DXGI_OFFER_RESOURCE_PRIORITY priority) override {
        return dxgi2->OfferResources(count, resources, priority);
    }
    HRESULT STDMETHODCALLTYPE ReclaimResources(UINT count, IDXGIResource* const* resources,
                                               BOOL* discarded) override {
        return dxgi2->ReclaimResources(count, resources, discarded);
    }
    HRESULT STDMETHODCALLTYPE EnqueueSetEvent(HANDLE event) override { return dxgi2->EnqueueSetEvent(event); }
    void STDMETHODCALLTYPE Trim() override { dxgi3->Trim(); }
    HRESULT STDMETHODCALLTYPE OfferResources1(UINT count, IDXGIResource* const* resources,
            DXGI_OFFER_RESOURCE_PRIORITY priority, UINT flags) override {
        return dxgi4->OfferResources1(count, resources, priority, flags);
    }
    HRESULT STDMETHODCALLTYPE ReclaimResources1(UINT count, IDXGIResource* const* resources,
            DXGI_RECLAIM_RESOURCE_RESULTS* results) override {
        return dxgi4->ReclaimResources1(count, resources, results);
    }
    HRESULT STDMETHODCALLTYPE CreateBuffer(
        const D3D11_BUFFER_DESC *pDesc,
        const D3D11_SUBRESOURCE_DATA *pInitialData,
        ID3D11Buffer **ppBuffer) override {
        return real->CreateBuffer(pDesc, pInitialData, ppBuffer);
    }
    HRESULT STDMETHODCALLTYPE CreateTexture1D(
        const D3D11_TEXTURE1D_DESC *pDesc,
        const D3D11_SUBRESOURCE_DATA *pInitialData,
        ID3D11Texture1D **ppTexture1D) override {
        return real->CreateTexture1D(pDesc, pInitialData, ppTexture1D);
    }
    HRESULT STDMETHODCALLTYPE CreateTexture2D(
        const D3D11_TEXTURE2D_DESC *pDesc,
        const D3D11_SUBRESOURCE_DATA *pInitialData,
        ID3D11Texture2D **ppTexture2D) override {
        return real->CreateTexture2D(pDesc, pInitialData, ppTexture2D);
    }
    HRESULT STDMETHODCALLTYPE CreateTexture3D(
        const D3D11_TEXTURE3D_DESC *pDesc,
        const D3D11_SUBRESOURCE_DATA *pInitialData,
        ID3D11Texture3D **ppTexture3D) override {
        return real->CreateTexture3D(pDesc, pInitialData, ppTexture3D);
    }
    HRESULT STDMETHODCALLTYPE CreateShaderResourceView(
        ID3D11Resource *pResource,
        const D3D11_SHADER_RESOURCE_VIEW_DESC *pDesc,
        ID3D11ShaderResourceView **ppSRView) override {
        return real->CreateShaderResourceView(pResource, pDesc, ppSRView);
    }
    HRESULT STDMETHODCALLTYPE CreateUnorderedAccessView(
        ID3D11Resource *pResource,
        const D3D11_UNORDERED_ACCESS_VIEW_DESC *pDesc,
        ID3D11UnorderedAccessView **ppUAView) override {
        return real->CreateUnorderedAccessView(pResource, pDesc, ppUAView);
    }
    HRESULT STDMETHODCALLTYPE CreateRenderTargetView(
        ID3D11Resource *pResource,
        const D3D11_RENDER_TARGET_VIEW_DESC *pDesc,
        ID3D11RenderTargetView **ppRTView) override {
        return real->CreateRenderTargetView(pResource, pDesc, ppRTView);
    }
    HRESULT STDMETHODCALLTYPE CreateDepthStencilView(
        ID3D11Resource *pResource,
        const D3D11_DEPTH_STENCIL_VIEW_DESC *pDesc,
        ID3D11DepthStencilView **ppDepthStencilView) override {
        return real->CreateDepthStencilView(pResource, pDesc, ppDepthStencilView);
    }
    HRESULT STDMETHODCALLTYPE CreateInputLayout(
        const D3D11_INPUT_ELEMENT_DESC *pInputElementDescs,
        UINT NumElements,
        const void *pShaderBytecodeWithInputSignature,
        SIZE_T BytecodeLength,
        ID3D11InputLayout **ppInputLayout) override {
        auto hr = real->CreateInputLayout(pInputElementDescs, NumElements, pShaderBytecodeWithInputSignature, BytecodeLength, ppInputLayout);
        if (SUCCEEDED(hr) && ppInputLayout && *ppInputLayout &&
            !Resources::layout(*ppInputLayout, pInputElementDescs, NumElements, pShaderBytecodeWithInputSignature, BytecodeLength)) error("layout metadata");
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateVertexShader(
        const void *pShaderBytecode,
        SIZE_T BytecodeLength,
        ID3D11ClassLinkage *pClassLinkage,
        ID3D11VertexShader **ppVertexShader) override {
        auto hr = real->CreateVertexShader(pShaderBytecode, BytecodeLength, pClassLinkage, ppVertexShader);
        if (SUCCEEDED(hr) && ppVertexShader && *ppVertexShader &&
            !Resources::shader(*ppVertexShader, pShaderBytecode, BytecodeLength)) error("shader metadata");
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateGeometryShader(
        const void *pShaderBytecode,
        SIZE_T BytecodeLength,
        ID3D11ClassLinkage *pClassLinkage,
        ID3D11GeometryShader **ppGeometryShader) override {
        auto hr = real->CreateGeometryShader(pShaderBytecode, BytecodeLength, pClassLinkage, ppGeometryShader);
        if (SUCCEEDED(hr) && ppGeometryShader && *ppGeometryShader &&
            !Resources::shader(*ppGeometryShader, pShaderBytecode, BytecodeLength)) error("shader metadata");
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateGeometryShaderWithStreamOutput(
        const void *pShaderBytecode,
        SIZE_T BytecodeLength,
        const D3D11_SO_DECLARATION_ENTRY *pSODeclaration,
        UINT NumEntries,
        const UINT *pBufferStrides,
        UINT NumStrides,
        UINT RasterizedStream,
        ID3D11ClassLinkage *pClassLinkage,
        ID3D11GeometryShader **ppGeometryShader) override {
        return real->CreateGeometryShaderWithStreamOutput(pShaderBytecode, BytecodeLength, pSODeclaration, NumEntries, pBufferStrides, NumStrides, RasterizedStream, pClassLinkage, ppGeometryShader);
    }
    HRESULT STDMETHODCALLTYPE CreatePixelShader(
        const void *pShaderBytecode,
        SIZE_T BytecodeLength,
        ID3D11ClassLinkage *pClassLinkage,
        ID3D11PixelShader **ppPixelShader) override {
        auto hr = real->CreatePixelShader(pShaderBytecode, BytecodeLength, pClassLinkage, ppPixelShader);
        if (SUCCEEDED(hr) && ppPixelShader && *ppPixelShader &&
            !Resources::shader(*ppPixelShader, pShaderBytecode, BytecodeLength)) error("shader metadata");
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateHullShader(
        const void *pShaderBytecode,
        SIZE_T BytecodeLength,
        ID3D11ClassLinkage *pClassLinkage,
        ID3D11HullShader **ppHullShader) override {
        auto hr = real->CreateHullShader(pShaderBytecode, BytecodeLength, pClassLinkage, ppHullShader);
        if (SUCCEEDED(hr) && ppHullShader && *ppHullShader &&
            !Resources::shader(*ppHullShader, pShaderBytecode, BytecodeLength)) error("shader metadata");
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateDomainShader(
        const void *pShaderBytecode,
        SIZE_T BytecodeLength,
        ID3D11ClassLinkage *pClassLinkage,
        ID3D11DomainShader **ppDomainShader) override {
        auto hr = real->CreateDomainShader(pShaderBytecode, BytecodeLength, pClassLinkage, ppDomainShader);
        if (SUCCEEDED(hr) && ppDomainShader && *ppDomainShader &&
            !Resources::shader(*ppDomainShader, pShaderBytecode, BytecodeLength)) error("shader metadata");
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateComputeShader(
        const void *pShaderBytecode,
        SIZE_T BytecodeLength,
        ID3D11ClassLinkage *pClassLinkage,
        ID3D11ComputeShader **ppComputeShader) override {
        auto hr = real->CreateComputeShader(pShaderBytecode, BytecodeLength, pClassLinkage, ppComputeShader);
        if (SUCCEEDED(hr) && ppComputeShader && *ppComputeShader &&
            !Resources::shader(*ppComputeShader, pShaderBytecode, BytecodeLength)) error("shader metadata");
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateClassLinkage(ID3D11ClassLinkage **ppLinkage) override {
        return real->CreateClassLinkage(ppLinkage);
    }
    HRESULT STDMETHODCALLTYPE CreateBlendState(
        const D3D11_BLEND_DESC *pBlendStateDesc,
        ID3D11BlendState **ppBlendState) override {
        return real->CreateBlendState(pBlendStateDesc, ppBlendState);
    }
    HRESULT STDMETHODCALLTYPE CreateDepthStencilState(
        const D3D11_DEPTH_STENCIL_DESC *pDepthStencilDesc,
        ID3D11DepthStencilState **ppDepthStencilState) override {
        return real->CreateDepthStencilState(pDepthStencilDesc, ppDepthStencilState);
    }
    HRESULT STDMETHODCALLTYPE CreateRasterizerState(
        const D3D11_RASTERIZER_DESC *pRasterizerDesc,
        ID3D11RasterizerState **ppRasterizerState) override {
        return real->CreateRasterizerState(pRasterizerDesc, ppRasterizerState);
    }
    HRESULT STDMETHODCALLTYPE CreateSamplerState(
        const D3D11_SAMPLER_DESC *pSamplerDesc,
        ID3D11SamplerState **ppSamplerState) override {
        return real->CreateSamplerState(pSamplerDesc, ppSamplerState);
    }
    HRESULT STDMETHODCALLTYPE CreateQuery(const D3D11_QUERY_DESC *pQueryDesc, ID3D11Query **ppQuery) override {
        return real->CreateQuery(pQueryDesc, ppQuery);
    }
    HRESULT STDMETHODCALLTYPE CreatePredicate(
        const D3D11_QUERY_DESC *pPredicateDesc,
        ID3D11Predicate **ppPredicate) override {
        return real->CreatePredicate(pPredicateDesc, ppPredicate);
    }
    HRESULT STDMETHODCALLTYPE CreateCounter(
        const D3D11_COUNTER_DESC *pCounterDesc,
        ID3D11Counter **ppCounter) override {
        return real->CreateCounter(pCounterDesc, ppCounter);
    }
    HRESULT STDMETHODCALLTYPE CreateDeferredContext(
        UINT ContextFlags,
        ID3D11DeviceContext **ppDeferredContext) override {
        return real->CreateDeferredContext(ContextFlags, ppDeferredContext);
    }
    HRESULT STDMETHODCALLTYPE OpenSharedResource(
        HANDLE hResource,
        REFIID ReturnedInterface,
        void **ppResource) override {
        return real->OpenSharedResource(hResource, ReturnedInterface, ppResource);
    }
    HRESULT STDMETHODCALLTYPE CheckFormatSupport(DXGI_FORMAT Format, UINT *pFormatSupport) override {
        return real->CheckFormatSupport(Format, pFormatSupport);
    }
    HRESULT STDMETHODCALLTYPE CheckMultisampleQualityLevels(
        DXGI_FORMAT Format,
        UINT SampleCount,
        UINT *pNumQualityLevels) override {
        return real->CheckMultisampleQualityLevels(Format, SampleCount, pNumQualityLevels);
    }
    void STDMETHODCALLTYPE CheckCounterInfo(D3D11_COUNTER_INFO *pCounterInfo) override {
        return real->CheckCounterInfo(pCounterInfo);
    }
    HRESULT STDMETHODCALLTYPE CheckCounter(
        const D3D11_COUNTER_DESC *pDesc,
        D3D11_COUNTER_TYPE *pType,
        UINT *pActiveCounters,
        LPSTR szName,
        UINT *pNameLength,
        LPSTR szUnits,
        UINT *pUnitsLength,
        LPSTR szDescription,
        UINT *pDescriptionLength) override {
        return real->CheckCounter(pDesc, pType, pActiveCounters, szName, pNameLength, szUnits, pUnitsLength, szDescription, pDescriptionLength);
    }
    HRESULT STDMETHODCALLTYPE CheckFeatureSupport(
        D3D11_FEATURE Feature,
        void *pFeatureSupportData,
        UINT FeatureSupportDataSize) override {
        return real->CheckFeatureSupport(Feature, pFeatureSupportData, FeatureSupportDataSize);
    }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, UINT *pDataSize, void *pData) override {
        return real->GetPrivateData(guid, pDataSize, pData);
    }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, UINT DataSize, const void *pData) override {
        return real->SetPrivateData(guid, DataSize, pData);
    }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID guid, const IUnknown *pData) override {
        return real->SetPrivateDataInterface(guid, pData);
    }
    D3D_FEATURE_LEVEL STDMETHODCALLTYPE GetFeatureLevel() override {
        return real->GetFeatureLevel();
    }
    UINT STDMETHODCALLTYPE GetCreationFlags() override {
        return real->GetCreationFlags();
    }
    HRESULT STDMETHODCALLTYPE GetDeviceRemovedReason() override {
        return real->GetDeviceRemovedReason();
    }
    void STDMETHODCALLTYPE GetImmediateContext(ID3D11DeviceContext **ppImmediateContext) override {
        if (ppImmediateContext) retainedContext.CopyTo(ppImmediateContext);
    }
    HRESULT STDMETHODCALLTYPE SetExceptionMode(UINT RaiseFlags) override {
        return real->SetExceptionMode(RaiseFlags);
    }
    UINT STDMETHODCALLTYPE GetExceptionMode() override {
        return real->GetExceptionMode();
    }
};

// A context can outlive every application device reference. No strong cycle:
// recover the existing wrapper or re-create it from the real context.
void contextDevice(ID3D11DeviceContext* context, ID3D11Device** out) noexcept {
    if (!out) return;
    *out = nullptr;
    boundary([&] {
        ComPtr<ID3D11Device> device;
        context->GetDevice(&device);
        *out = Device::wrap(device.Get(), context).Detach();
        return S_OK;
    });
}
const auto installContextLookup = (getContextDevice = contextDevice);

class SwapChain final : public Wrapper<IDXGISwapChain4, IDXGISwapChain, SwapChain> {
    ComPtr<Device> owner;
    ComPtr<IDXGIFactory> factory;
    ComPtr<IDXGISwapChain1> v1{query<IDXGISwapChain1>(real.Get())};
    ComPtr<IDXGISwapChain2> v2{query<IDXGISwapChain2>(real.Get())};
    ComPtr<IDXGISwapChain3> v3{query<IDXGISwapChain3>(real.Get())};
    ComPtr<IDXGISwapChain4> v4{query<IDXGISwapChain4>(real.Get())};
    Capture capture; // Releases commands and back-buffer references first.
public:
    SwapChain(IDXGISwapChain* chain, Device* device, IDXGIFactory* parent)
        : Wrapper(chain), owner(device), factory(parent) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDXGIObject) ||
            iid == __uuidof(IDXGIDeviceSubObject) || iid == __uuidof(IDXGISwapChain))
            return expose(this, out);
        if (iid == __uuidof(IDXGISwapChain1)) return expose(v1 ? this : nullptr, out);
        if (iid == __uuidof(IDXGISwapChain2)) return expose(v2 ? this : nullptr, out);
        if (iid == __uuidof(IDXGISwapChain3)) return expose(v3 ? this : nullptr, out);
        if (iid == __uuidof(IDXGISwapChain4)) return expose(v4 ? this : nullptr, out);
        return interop(real.Get(), iid, out);
    }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID riid, void** parent) override {
        return factory->QueryInterface(riid, parent);
    }
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID riid, void** device) override {
        return owner->QueryInterface(riid, device);
    }
    HRESULT STDMETHODCALLTYPE Present(UINT interval, UINT flags) override {
        return capture.present(real.Get(), owner->real.Get(), owner->immediate.Get(), flags,
                               [&] { return real->Present(interval, flags); });
    }
    HRESULT STDMETHODCALLTYPE GetBuffer(UINT buffer_idx, REFIID riid, void **surface) override {
        return real->GetBuffer(buffer_idx, riid, surface);
    }
    HRESULT STDMETHODCALLTYPE SetFullscreenState(WINBOOL fullscreen, IDXGIOutput *target) override {
        return real->SetFullscreenState(fullscreen, target);
    }
    HRESULT STDMETHODCALLTYPE GetFullscreenState(WINBOOL *fullscreen, IDXGIOutput **target) override {
        return real->GetFullscreenState(fullscreen, target);
    }
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC *desc) override {
        return real->GetDesc(desc);
    }
    HRESULT STDMETHODCALLTYPE ResizeBuffers(
        UINT buffer_count,
        UINT width,
        UINT height,
        DXGI_FORMAT format,
        UINT flags) override {
        capture.beforeResize();
        return real->ResizeBuffers(buffer_count, width, height, format, flags);
    }
    HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC *target_mode_desc) override {
        return real->ResizeTarget(target_mode_desc);
    }
    HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput **output) override {
        return real->GetContainingOutput(output);
    }
    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS *stats) override {
        return real->GetFrameStatistics(stats);
    }
    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT *last_present_count) override {
        return real->GetLastPresentCount(last_present_count);
    }
    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_SWAP_CHAIN_DESC1 *pDesc) override {
        return v1->GetDesc1(pDesc);
    }
    HRESULT STDMETHODCALLTYPE GetFullscreenDesc(DXGI_SWAP_CHAIN_FULLSCREEN_DESC *pDesc) override {
        return v1->GetFullscreenDesc(pDesc);
    }
    HRESULT STDMETHODCALLTYPE GetHwnd(HWND *pHwnd) override {
        return v1->GetHwnd(pHwnd);
    }
    HRESULT STDMETHODCALLTYPE GetCoreWindow(REFIID refiid, void **ppUnk) override {
        return v1->GetCoreWindow(refiid, ppUnk);
    }
    HRESULT STDMETHODCALLTYPE Present1(
        UINT SyncInterval,
        UINT PresentFlags,
        const DXGI_PRESENT_PARAMETERS *pPresentParameters) override {
        return capture.present(real.Get(), owner->real.Get(), owner->immediate.Get(), PresentFlags,
                               [&] { return v1->Present1(SyncInterval, PresentFlags, pPresentParameters); });
    }
    WINBOOL STDMETHODCALLTYPE IsTemporaryMonoSupported() override {
        return v1->IsTemporaryMonoSupported();
    }
    HRESULT STDMETHODCALLTYPE GetRestrictToOutput(IDXGIOutput **ppRestrictToOutput) override {
        return v1->GetRestrictToOutput(ppRestrictToOutput);
    }
    HRESULT STDMETHODCALLTYPE SetBackgroundColor(const DXGI_RGBA *pColor) override {
        return v1->SetBackgroundColor(pColor);
    }
    HRESULT STDMETHODCALLTYPE GetBackgroundColor(DXGI_RGBA *pColor) override {
        return v1->GetBackgroundColor(pColor);
    }
    HRESULT STDMETHODCALLTYPE SetRotation(DXGI_MODE_ROTATION Rotation) override {
        return v1->SetRotation(Rotation);
    }
    HRESULT STDMETHODCALLTYPE GetRotation(DXGI_MODE_ROTATION *pRotation) override {
        return v1->GetRotation(pRotation);
    }
    HRESULT STDMETHODCALLTYPE SetSourceSize(UINT w, UINT h) override { return v2->SetSourceSize(w, h); }
    HRESULT STDMETHODCALLTYPE GetSourceSize(UINT* w, UINT* h) override { return v2->GetSourceSize(w, h); }
    HRESULT STDMETHODCALLTYPE SetMaximumFrameLatency(UINT n) override { return v2->SetMaximumFrameLatency(n); }
    HRESULT STDMETHODCALLTYPE GetMaximumFrameLatency(UINT* n) override { return v2->GetMaximumFrameLatency(n); }
    HANDLE STDMETHODCALLTYPE GetFrameLatencyWaitableObject() override { return v2->GetFrameLatencyWaitableObject(); }
    HRESULT STDMETHODCALLTYPE SetMatrixTransform(const DXGI_MATRIX_3X2_F* m) override { return v2->SetMatrixTransform(m); }
    HRESULT STDMETHODCALLTYPE GetMatrixTransform(DXGI_MATRIX_3X2_F* m) override { return v2->GetMatrixTransform(m); }
    UINT STDMETHODCALLTYPE GetCurrentBackBufferIndex() override { return v3->GetCurrentBackBufferIndex(); }
    HRESULT STDMETHODCALLTYPE CheckColorSpaceSupport(DXGI_COLOR_SPACE_TYPE space, UINT* support) override {
        return v3->CheckColorSpaceSupport(space, support);
    }
    HRESULT STDMETHODCALLTYPE SetColorSpace1(DXGI_COLOR_SPACE_TYPE space) override {
        return v3->SetColorSpace1(space);
    }
    HRESULT STDMETHODCALLTYPE ResizeBuffers1(UINT n, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags,
            const UINT* nodes, IUnknown* const* queues) override {
        capture.beforeResize();
        return v3->ResizeBuffers1(n, w, h, fmt, flags, nodes, queues);
    }
    HRESULT STDMETHODCALLTYPE SetHDRMetaData(DXGI_HDR_METADATA_TYPE type, UINT size, void* data) override {
        return v4->SetHDRMetaData(type, size, data);
    }
};

// The device -> adapter -> factory path is also a swap-chain creation path.
// Keep the public adapter identity here and unwrap it before D3D11 sees it.
class Adapter final : public Wrapper<IDXGIAdapter4, IDXGIAdapter, Adapter> {
    ComPtr<IDXGIFactory> factory;
    ComPtr<IDXGIAdapter1> v1{query<IDXGIAdapter1>(real.Get())};
    ComPtr<IDXGIAdapter2> v2{query<IDXGIAdapter2>(real.Get())};
    ComPtr<IDXGIAdapter3> v3{query<IDXGIAdapter3>(real.Get())};
    ComPtr<IDXGIAdapter4> v4{query<IDXGIAdapter4>(real.Get())};
public:
    Adapter(IDXGIAdapter* adapter, IDXGIFactory* parent) : Wrapper(adapter), factory(parent) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDXGIObject) || iid == __uuidof(IDXGIAdapter))
            return expose(this, out);
        if (iid == __uuidof(IDXGIAdapter1)) return expose(v1 ? this : nullptr, out);
        if (iid == __uuidof(IDXGIAdapter2)) return expose(v2 ? this : nullptr, out);
        if (iid == __uuidof(IDXGIAdapter3)) return expose(v3 ? this : nullptr, out);
        if (iid == __uuidof(IDXGIAdapter4)) return expose(v4 ? this : nullptr, out);
        return interop(real.Get(), iid, out);
    }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID iid, void** out) override;
    HRESULT STDMETHODCALLTYPE EnumOutputs(UINT i, IDXGIOutput** out) override { return real->EnumOutputs(i, out); }
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_ADAPTER_DESC* desc) override { return real->GetDesc(desc); }
    HRESULT STDMETHODCALLTYPE CheckInterfaceSupport(REFGUID iid, LARGE_INTEGER* version) override {
        return real->CheckInterfaceSupport(iid, version);
    }
    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_ADAPTER_DESC1* desc) override { return v1->GetDesc1(desc); }
    HRESULT STDMETHODCALLTYPE GetDesc2(DXGI_ADAPTER_DESC2* desc) override { return v2->GetDesc2(desc); }
    HRESULT STDMETHODCALLTYPE RegisterHardwareContentProtectionTeardownStatusEvent(HANDLE e, DWORD* c) override {
        return v3->RegisterHardwareContentProtectionTeardownStatusEvent(e, c);
    }
    void STDMETHODCALLTYPE UnregisterHardwareContentProtectionTeardownStatus(DWORD c) override {
        v3->UnregisterHardwareContentProtectionTeardownStatus(c);
    }
    HRESULT STDMETHODCALLTYPE QueryVideoMemoryInfo(UINT node, DXGI_MEMORY_SEGMENT_GROUP group,
                                                   DXGI_QUERY_VIDEO_MEMORY_INFO* info) override {
        return v3->QueryVideoMemoryInfo(node, group, info);
    }
    HRESULT STDMETHODCALLTYPE SetVideoMemoryReservation(UINT node, DXGI_MEMORY_SEGMENT_GROUP group, UINT64 n) override {
        return v3->SetVideoMemoryReservation(node, group, n);
    }
    HRESULT STDMETHODCALLTYPE RegisterVideoMemoryBudgetChangeNotificationEvent(HANDLE e, DWORD* c) override {
        return v3->RegisterVideoMemoryBudgetChangeNotificationEvent(e, c);
    }
    void STDMETHODCALLTYPE UnregisterVideoMemoryBudgetChangeNotification(DWORD c) override {
        v3->UnregisterVideoMemoryBudgetChangeNotification(c);
    }
    HRESULT STDMETHODCALLTYPE GetDesc3(DXGI_ADAPTER_DESC3* desc) override { return v4->GetDesc3(desc); }
};

template<class T, class F>
HRESULT getAdapter(IDXGIFactory* parent, REFIID iid, void** out, F&& call) noexcept {
    if (!out) return E_POINTER;
    *out = nullptr;
    return boundary([&]() -> HRESULT {
        ComPtr<T> real;
        HRESULT hr = call(real.GetAddressOf());
        if (FAILED(hr)) return hr;
        if (!real) return E_FAIL;
        auto proxy = Adapter::find(real.Get());
        if (!proxy) proxy = Adapter::find(real.Get(), makeProxy<Adapter>(real.Get(), parent));
        return proxy->QueryInterface(iid, out);
    });
}

HRESULT Device::GetAdapter(IDXGIAdapter** out) {
    return getAdapter<IDXGIAdapter>(nullptr, __uuidof(IDXGIAdapter), reinterpret_cast<void**>(out),
        [&](IDXGIAdapter** a) { return dxgi->GetAdapter(a); });
}

HRESULT Device::GetParent(REFIID iid, void** out) {
    return getAdapter<IDXGIAdapter>(nullptr, iid, out,
        [&](IDXGIAdapter** a) { return dxgi->GetParent(IID_PPV_ARGS(a)); });
}

class Factory final : public Wrapper<IDXGIFactory7, IDXGIFactory, Factory> {
    ComPtr<IDXGIFactory1> v1{query<IDXGIFactory1>(real.Get())};
    ComPtr<IDXGIFactory2> v2{query<IDXGIFactory2>(real.Get())};
    ComPtr<IDXGIFactory3> v3{query<IDXGIFactory3>(real.Get())};
    ComPtr<IDXGIFactory4> v4{query<IDXGIFactory4>(real.Get())};
    ComPtr<IDXGIFactory5> v5{query<IDXGIFactory5>(real.Get())};
    ComPtr<IDXGIFactory6> v6{query<IDXGIFactory6>(real.Get())};
    ComPtr<IDXGIFactory7> v7{query<IDXGIFactory7>(real.Get())};

    template<class T, class F>
    HRESULT create(IUnknown* input, T** out, F&& call) noexcept {
        if (!out) return DXGI_ERROR_INVALID_CALL;
        *out = nullptr;
        return boundary([&]() -> HRESULT {
            auto owner = Device::find(input);
            ComPtr<T> chain;
            HRESULT hr = call(owner ? owner->real.Get() : input, chain.GetAddressOf());
            if (FAILED(hr)) return hr;
            if (!chain) return E_FAIL;
            // Keep internal calls from the real D3D runtime transparent.
            if (!owner) {
                *out = chain.Detach();
                return hr;
            }
            auto proxy = makeProxy<SwapChain>(chain.Get(), owner.Get(), this);
            return proxy->QueryInterface(IID_PPV_ARGS(out));
        });
    }
public:
    using Wrapper::Wrapper;
    static ComPtr<Factory> wrap(IDXGIFactory* object) {
        if (auto existing = find(object)) return existing;
        if (!object) throw std::runtime_error("missing DXGI factory");
        return find(object, makeProxy<Factory>(object));
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDXGIObject) || iid == __uuidof(IDXGIFactory))
            return expose(this, out);
        if (iid == __uuidof(IDXGIFactory1)) return expose(v1 ? this : nullptr, out);
        if (iid == __uuidof(IDXGIFactory2)) return expose(v2 ? this : nullptr, out);
        if (iid == __uuidof(IDXGIFactory3)) return expose(v3 ? this : nullptr, out);
        if (iid == __uuidof(IDXGIFactory4)) return expose(v4 ? this : nullptr, out);
        if (iid == __uuidof(IDXGIFactory5)) return expose(v5 ? this : nullptr, out);
        if (iid == __uuidof(IDXGIFactory6)) return expose(v6 ? this : nullptr, out);
        if (iid == __uuidof(IDXGIFactory7)) return expose(v7 ? this : nullptr, out);
        return interop(real.Get(), iid, out);
    }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID riid, void **parent) override {
        return real->GetParent(riid, parent);
    }
    HRESULT STDMETHODCALLTYPE EnumAdapters(UINT adapter_idx, IDXGIAdapter **adapter) override {
        return getAdapter<IDXGIAdapter>(this, __uuidof(IDXGIAdapter), reinterpret_cast<void**>(adapter),
            [&](IDXGIAdapter** a) { return real->EnumAdapters(adapter_idx, a); });
    }
    HRESULT STDMETHODCALLTYPE MakeWindowAssociation(HWND window, UINT flags) override {
        return real->MakeWindowAssociation(window, flags);
    }
    HRESULT STDMETHODCALLTYPE GetWindowAssociation(HWND *window) override {
        return real->GetWindowAssociation(window);
    }
    HRESULT STDMETHODCALLTYPE CreateSwapChain(
        IUnknown *device,
        DXGI_SWAP_CHAIN_DESC *desc,
        IDXGISwapChain **swapchain) override {
        return create(device, swapchain, [&](IUnknown* d, IDXGISwapChain** out) {
            return real->CreateSwapChain(d, desc, out);
        });
    }
    HRESULT STDMETHODCALLTYPE CreateSoftwareAdapter(HMODULE swrast, IDXGIAdapter **adapter) override {
        return getAdapter<IDXGIAdapter>(this, __uuidof(IDXGIAdapter), reinterpret_cast<void**>(adapter),
            [&](IDXGIAdapter** a) { return real->CreateSoftwareAdapter(swrast, a); });
    }
    HRESULT STDMETHODCALLTYPE EnumAdapters1(UINT Adapter, IDXGIAdapter1 **ppAdapter) override {
        return getAdapter<IDXGIAdapter1>(this, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(ppAdapter),
            [&](IDXGIAdapter1** a) { return v1->EnumAdapters1(Adapter, a); });
    }
    WINBOOL STDMETHODCALLTYPE IsCurrent() override {
        return v1->IsCurrent();
    }
    WINBOOL STDMETHODCALLTYPE IsWindowedStereoEnabled() override {
        return v2->IsWindowedStereoEnabled();
    }
    HRESULT STDMETHODCALLTYPE CreateSwapChainForHwnd(
        IUnknown *pDevice,
        HWND hWnd,
        const DXGI_SWAP_CHAIN_DESC1 *pDesc,
        const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *pFullscreenDesc,
        IDXGIOutput *pRestrictToOutput,
        IDXGISwapChain1 **ppSwapChain) override {
        return create(pDevice, ppSwapChain, [&](IUnknown* d, IDXGISwapChain1** out) {
            return v2->CreateSwapChainForHwnd(d, hWnd, pDesc, pFullscreenDesc, pRestrictToOutput, out);
        });
    }
    HRESULT STDMETHODCALLTYPE CreateSwapChainForCoreWindow(
        IUnknown *pDevice,
        IUnknown *pWindow,
        const DXGI_SWAP_CHAIN_DESC1 *pDesc,
        IDXGIOutput *pRestrictToOutput,
        IDXGISwapChain1 **ppSwapChain) override {
        return create(pDevice, ppSwapChain, [&](IUnknown* d, IDXGISwapChain1** out) {
            return v2->CreateSwapChainForCoreWindow(d, pWindow, pDesc, pRestrictToOutput, out);
        });
    }
    HRESULT STDMETHODCALLTYPE GetSharedResourceAdapterLuid(HANDLE hResource, LUID *pLuid) override {
        return v2->GetSharedResourceAdapterLuid(hResource, pLuid);
    }
    HRESULT STDMETHODCALLTYPE RegisterStereoStatusWindow(HWND WindowHandle, UINT wMsg, DWORD *pdwCookie) override {
        return v2->RegisterStereoStatusWindow(WindowHandle, wMsg, pdwCookie);
    }
    HRESULT STDMETHODCALLTYPE RegisterStereoStatusEvent(HANDLE hEvent, DWORD *pdwCookie) override {
        return v2->RegisterStereoStatusEvent(hEvent, pdwCookie);
    }
    void STDMETHODCALLTYPE UnregisterStereoStatus(DWORD dwCookie) override {
        return v2->UnregisterStereoStatus(dwCookie);
    }
    HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusWindow(
        HWND WindowHandle,
        UINT wMsg,
        DWORD *pdwCookie) override {
        return v2->RegisterOcclusionStatusWindow(WindowHandle, wMsg, pdwCookie);
    }
    HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusEvent(HANDLE hEvent, DWORD *pdwCookie) override {
        return v2->RegisterOcclusionStatusEvent(hEvent, pdwCookie);
    }
    void STDMETHODCALLTYPE UnregisterOcclusionStatus(DWORD dwCookie) override {
        return v2->UnregisterOcclusionStatus(dwCookie);
    }
    HRESULT STDMETHODCALLTYPE CreateSwapChainForComposition(
        IUnknown *pDevice,
        const DXGI_SWAP_CHAIN_DESC1 *pDesc,
        IDXGIOutput *pRestrictToOutput,
        IDXGISwapChain1 **ppSwapChain) override {
        return create(pDevice, ppSwapChain, [&](IUnknown* d, IDXGISwapChain1** out) {
            return v2->CreateSwapChainForComposition(d, pDesc, pRestrictToOutput, out);
        });
    }
    UINT STDMETHODCALLTYPE GetCreationFlags() override { return v3->GetCreationFlags(); }
    HRESULT STDMETHODCALLTYPE EnumAdapterByLuid(LUID luid, REFIID iid, void** out) override {
        return getAdapter<IDXGIAdapter>(this, iid, out,
            [&](IDXGIAdapter** a) { return v4->EnumAdapterByLuid(luid, IID_PPV_ARGS(a)); });
    }
    HRESULT STDMETHODCALLTYPE EnumWarpAdapter(REFIID iid, void** out) override {
        return getAdapter<IDXGIAdapter>(this, iid, out,
            [&](IDXGIAdapter** a) { return v4->EnumWarpAdapter(IID_PPV_ARGS(a)); });
    }
    HRESULT STDMETHODCALLTYPE CheckFeatureSupport(DXGI_FEATURE feature, void* data, UINT size) override {
        return v5->CheckFeatureSupport(feature, data, size);
    }
    HRESULT STDMETHODCALLTYPE EnumAdapterByGpuPreference(UINT i, DXGI_GPU_PREFERENCE pref,
                                                          REFIID iid, void** out) override {
        return getAdapter<IDXGIAdapter>(this, iid, out,
            [&](IDXGIAdapter** a) { return v6->EnumAdapterByGpuPreference(i, pref, IID_PPV_ARGS(a)); });
    }
    HRESULT STDMETHODCALLTYPE RegisterAdaptersChangedEvent(HANDLE e, DWORD* cookie) override {
        return v7->RegisterAdaptersChangedEvent(e, cookie);
    }
    HRESULT STDMETHODCALLTYPE UnregisterAdaptersChangedEvent(DWORD cookie) override {
        return v7->UnregisterAdaptersChangedEvent(cookie);
    }
};

HRESULT Adapter::GetParent(REFIID iid, void** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (factory) return factory->QueryInterface(iid, out);
    return boundary([&] {
        ComPtr<IDXGIFactory> parent;
        HRESULT hr = real->GetParent(IID_PPV_ARGS(&parent));
        if (FAILED(hr)) return hr;
        return Factory::wrap(parent.Get())->QueryInterface(iid, out);
    });
}
