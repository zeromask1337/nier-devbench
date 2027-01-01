// DevBench only. Recording wraps the public Win64 interfaces used by the game.
// Replay keeps the candidate's real DXGI loader and issues the recorded D3D11
// commands on the title's own device, without advancing gameplay.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dxgi1_6.h>
#include <d3d11_4.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstdint>
#include <atomic>
#include <string>
#include <memory>
#include <stdexcept>
#include <cstring>
#include <utility>
#include "resources.hpp"
#include "commands.hpp"
#include "context_device.hpp"

using Microsoft::WRL::ComPtr;
namespace {
using File = std::unique_ptr<FILE, decltype(&fclose)>;

std::string variable(const char* name) {
    char value[4096];
    auto size = GetEnvironmentVariableA(name, value, sizeof(value));
    if (!size || size >= sizeof(value)) throw std::runtime_error(name);
    return std::string(value, size);
}

std::string marker(const char* name) {
    static const std::string base = "Z:" + variable("DEVBENCH_PROF_DIR") + "/frame.";
    return base + name;
}

// A marker or frame becomes visible only after the buffered writes and the
// close succeed. On any failure leave the previous final file untouched.
struct Output {
    std::string path, tmp;
    File file;

    explicit Output(std::string name)
        : path(std::move(name)), tmp(path + ".tmp"), file(fopen(tmp.c_str(), "wb"), fclose) {
        if (!file) throw std::runtime_error("create frame file");
    }
    void publish(DWORD flags = 0) {
        if (ferror(file.get()) || fclose(file.release()) ||
            !MoveFileExA(tmp.c_str(), path.c_str(), flags))
            throw std::runtime_error("publish frame file");
        tmp.clear();
    }
    ~Output() {
        file.reset();
        if (!tmp.empty()) DeleteFileA(tmp.c_str());
    }
};

void signal(const char* name, const std::string& value) {
    Output out(marker(name));
    if (fwrite(value.data(), 1, value.size(), out.file.get()) != value.size())
        throw std::runtime_error("frame signal write");
    out.publish(MOVEFILE_REPLACE_EXISTING);
}

void error(const char* description) noexcept {
    try { signal("fail", description); } catch (...) {}
}

// Only the diagnostic code can throw. Keep its exceptions out of the game
// and preserve HRESULTs from the actual D3D11 and DXGI calls.
template<class F>
HRESULT boundary(F&& call) noexcept {
    try { return call(); }
    catch (const std::bad_alloc&) { error("frame allocation"); return E_OUTOFMEMORY; }
    catch (const std::exception& e) { error(e.what()); }
    catch (...) { error("unexpected frame exception"); }
    return E_FAIL;
}

std::string request() {
    const auto path = marker("request");
    File file(fopen(path.c_str(), "rb"), fclose);
    if (!file) return {};
    char key[128] = {};
    auto size = fread(key, 1, sizeof(key), file.get());
    file.reset();
    if (size == 0 || size == sizeof(key) ||
        strspn(key, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != size ||
        !DeleteFileA(path.c_str()))
        throw std::runtime_error("invalid frame key");
    return key;
}

void check(HRESULT hr, const char* text) {
    if (FAILED(hr)) {
        char msg[160];
        snprintf(msg, sizeof(msg), "%s (0x%08lx)", text, static_cast<unsigned long>(hr));
        throw std::runtime_error(msg);
    }
}

template<typename F>
F sibling(const wchar_t* name, const char* proc) {
    wchar_t path[32768];
    const auto n = GetModuleFileNameW(nullptr, path, 32768);
    if (!n || n >= 32768) throw std::runtime_error("no image directory");
    const auto slash = wcsrchr(path, L'\\');
    if (!slash || wcscmp(slash + 1, L"NieRAutomata.exe") != 0)
        throw std::runtime_error("wrong image");
    auto full = std::wstring(path, slash - path + 1) + name;
    auto module = LoadLibraryExW(full.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) throw std::runtime_error("load sibling");
    FARPROC symbol = GetProcAddress(module, proc);
    if (!symbol) { FreeLibrary(module); throw std::runtime_error(proc); }
    F fn;
    static_assert(sizeof(fn) == sizeof(symbol));
    memcpy(&fn, &symbol, sizeof(fn));
    return fn;
}

struct FrameHeader {
    uint32_t magic = 0x3142444e, version = 1, width = 0, height = 0, format = 0, omitted = 0;
    int64_t resources = 0;
};
static_assert(sizeof(FrameHeader) == 32);

ComPtr<ID3D11Texture2D> getBackBuffer(IDXGISwapChain* chain, FrameHeader& h,
                                     D3D11_TEXTURE2D_DESC* description = nullptr) {
    ComPtr<ID3D11Texture2D> back;
    check(chain->GetBuffer(0, IID_PPV_ARGS(&back)), "back buffer");
    if (!back) throw std::runtime_error("missing back buffer");
    D3D11_TEXTURE2D_DESC desc{};
    back->GetDesc(&desc);
    if (desc.Width != 2560 || desc.Height != 1440 || desc.SampleDesc.Count != 1)
        throw std::runtime_error("unexpected swapchain extent or samples");
    if (description) *description = desc;
    h.width = desc.Width;
    h.height = desc.Height;
    h.format = desc.Format;
    return back;
}

std::string framePath(const std::string& key) {
    return variable("DEVBENCH_FRAME_DIR") + "/" + key + ".ndb";
}

// Independent of the later command-stream playback on either build.
void saveReference(IDXGISwapChain* chain, const std::string& key,
                   ID3D11Device* realDevice, ID3D11DeviceContext* immediate) {
    FrameHeader format;
    D3D11_TEXTURE2D_DESC desc{};
    auto back = getBackBuffer(chain, format, &desc);
    if (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM && desc.Format != DXGI_FORMAT_R10G10B10A2_UNORM)
        throw std::runtime_error("unexpected frame format");
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    check(realDevice->CreateTexture2D(&desc, nullptr, &staging), "reference staging");
    if (!staging) throw std::runtime_error("missing reference staging");
    {
        // A game predicate can suppress CopyResource. Restore it before Map,
        // even if the driver raises an exception during the diagnostic copy.
        struct Predication {
            ID3D11DeviceContext* context;
            ComPtr<ID3D11Predicate> predicate;
            BOOL value = FALSE;
            explicit Predication(ID3D11DeviceContext* c) : context(c) {
                context->GetPredication(&predicate, &value);
                if (predicate) context->SetPredication(nullptr, FALSE);
            }
            ~Predication() {
                if (predicate) context->SetPredication(predicate.Get(), value);
            }
        } restore(immediate);
        immediate->CopyResource(staging.Get(), back.Get());
    }
    D3D11_MAPPED_SUBRESOURCE map{};
    check(immediate->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "reference map");
    struct MapGuard {
        ID3D11DeviceContext* immediate;
        ID3D11Texture2D* texture;
        ~MapGuard() { immediate->Unmap(texture, 0); }
    } guard{immediate, staging.Get()};
    const size_t row = size_t(desc.Width) * 4;
    if (!map.pData || map.RowPitch < row || size_t(desc.Height - 1) * map.RowPitch + row > (512u << 20))
        throw std::runtime_error("invalid reference map");
    Output out(framePath(key) + ".ppm");
    if (fprintf(out.file.get(), "P6\n2560 1440\n255\n") < 0)
        throw std::runtime_error("reference file");
    for (unsigned y = 0; y < desc.Height; ++y) {
        uint8_t rgb[2560 * 3];
        auto bytes = static_cast<uint8_t*>(map.pData) + size_t(y) * map.RowPitch;
        for (unsigned x = 0; x < desc.Width; ++x) {
            uint32_t px;
            memcpy(&px, bytes + 4 * x, 4);
            for (unsigned k = 0; k < 3; ++k)
                rgb[3*x+k] = desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM ?
                    (px >> (8*k)) & 255 : (((px >> (10*k)) & 1023) * 255 + 511) / 1023;
        }
        if (fwrite(rgb, 1, sizeof(rgb), out.file.get()) != sizeof(rgb)) throw std::runtime_error("reference row");
    }
    out.publish();
}

struct Recording {
    FrameHeader header;
    std::string key;
    std::unique_ptr<Resources> resources;

    Recording(IDXGISwapChain* chain, std::string id, ID3D11Device* device, ID3D11DeviceContext* immediate)
        : key(std::move(id)) {
        auto back = getBackBuffer(chain, header);
        resources = std::make_unique<Resources>(device, immediate, back.Get());
        startCommands(*resources, immediate);
    }
    void finish(IDXGISwapChain* chain, ID3D11Device* device, ID3D11DeviceContext* immediate) {
        Output out(framePath(key));
        FILE* file = out.file.get();
        if (fwrite(&header, sizeof(header), 1, file) != 1)
            throw std::runtime_error("create frame");
        stopCommands(file);
        header.resources = _ftelli64(file);
        resources->write(file);
        header.omitted = resources->omittedAttachments();
        if (header.resources <= int64_t(sizeof(header)) || ferror(file) ||
            _fseeki64(file, 0, SEEK_SET) || fwrite(&header, sizeof(header), 1, file) != 1)
            throw std::runtime_error("frame header");
        saveReference(chain, key, device, immediate);
        out.publish();
        signal("done", key);
    }
    ~Recording() { resetCommands(); }
};

// Commands have one immediate-context owner. Both Present entry points use
// this same per-chain slot. A second chain cannot consume an in-flight frame.
class Capture {
    inline static std::atomic_flag busy = ATOMIC_FLAG_INIT;
    std::unique_ptr<Recording> recording;

    void cancel() noexcept {
        if (recording) {
            recording.reset();
            busy.clear();
        }
    }
public:
    ~Capture() { cancel(); }
    void beforeResize() noexcept {
        if (recording) {
            cancel(); // DXGI requires all references to the old back buffer to be released.
            error("swapchain resized during capture");
        }
    }

    template<class F>
    HRESULT present(IDXGISwapChain* chain, ID3D11Device* device, ID3D11DeviceContext* immediate,
                    UINT flags, F&& call) noexcept {
        if (flags & DXGI_PRESENT_TEST) return boundary(call);
        if (recording) {
            boundary([&] {
                recording->finish(chain, device, immediate);
                return S_OK;
            });
            cancel();
        }
        const HRESULT result = boundary(call);
        if (result == S_OK && !busy.test_and_set()) {
            boundary([&] {
                auto key = request();
                if (!key.empty())
                    recording = std::make_unique<Recording>(chain, std::move(key), device, immediate);
                return S_OK;
            });
            if (!recording) busy.clear();
        }
        return result;
    }
};

#include "forward.hpp"

class Playback {
    ComPtr<ID3D11Device> realDevice;
    ComPtr<ID3D11DeviceContext> immediate;
    ComPtr<IDXGIFactory2> factory;
    ComPtr<IDXGISwapChain1> chain;
    std::unique_ptr<Resources> resources;
    FrameHeader config;
    HWND window = nullptr;

    void clearFrame() {
        resetCommands();
        immediate->ClearState();
        resources.reset();
        immediate->Flush();
    }
public:
    Playback(ID3D11Device* device, ID3D11DeviceContext* context)
        : realDevice(device), immediate(context) {}
    void start() {
        window = CreateWindowExW(0, L"STATIC", L"DevBench frame playback", WS_POPUP | WS_VISIBLE,
            0, 0, 2560, 1440, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window) throw std::runtime_error("create replay window");
        signal("ready", "playback");
    }
    void load(const std::string& key) {
        File file(fopen(framePath(key).c_str(), "rb"), fclose);
        FrameHeader h{};
        if (!file || fread(&h, sizeof(h), 1, file.get()) != 1 || h.magic != config.magic ||
            h.version != config.version || h.width != 2560 || h.height != 1440 ||
            (h.format != DXGI_FORMAT_R8G8B8A8_UNORM && h.format != DXGI_FORMAT_R10G10B10A2_UNORM) ||
            h.resources <= int64_t(sizeof(h)) || h.resources > (1ll << 31))
            throw std::runtime_error("invalid frame header");
        if (!chain) {
            ComPtr<IDXGIDevice> device;
            ComPtr<IDXGIAdapter> adapter;
            check(realDevice->QueryInterface(IID_PPV_ARGS(&device)), "query DXGI device");
            if (!device) throw std::runtime_error("missing DXGI device");
            check(device->GetAdapter(&adapter), "get adapter");
            if (!adapter) throw std::runtime_error("missing replay adapter");
            check(adapter->GetParent(IID_PPV_ARGS(&factory)), "get factory");
            if (!factory) throw std::runtime_error("missing replay factory");
            DXGI_SWAP_CHAIN_DESC1 desc{};
            desc.Width = h.width;
            desc.Height = h.height;
            desc.Format = DXGI_FORMAT(h.format);
            desc.SampleDesc.Count = 1;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.BufferCount = 3;
            desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
            check(factory->CreateSwapChainForHwnd(realDevice.Get(), window, &desc, nullptr, nullptr, &chain),
                  "create replay swapchain");
            if (!chain) throw std::runtime_error("missing replay swapchain");
        }
        clearFrame();
        auto back = getBackBuffer(chain.Get(), config);
        if (config.format != h.format) throw std::runtime_error("back buffer format mismatch");
        resources = std::make_unique<Resources>(realDevice.Get(), immediate.Get(), back.Get());
        if (_fseeki64(file.get(), h.resources, SEEK_SET)) throw std::runtime_error("resources offset");
        resources->read(file.get());
        if (fgetc(file.get()) != EOF || ferror(file.get()) || _fseeki64(file.get(), sizeof(h), SEEK_SET))
            throw std::runtime_error("trailing resource data");
        readCommands(*resources, file.get());
        if (_ftelli64(file.get()) != h.resources) throw std::runtime_error("command length");
        if (h.omitted != resources->omittedAttachments()) throw std::runtime_error("attachment count mismatch");
        resources->prepareReplay();
        for (int i = 0; i < 32; ++i) play();
        signal("done", key);
    }
    void play() {
        resources->restart();
        playCommands(immediate.Get());
        check(chain->Present(0, 0), "replay present");
    }
    void run() {
        start();
        const auto heartbeat = marker("heartbeat");
        auto deadline = GetTickCount64() + 300000;
        for (unsigned frame = 0; GetTickCount64() < deadline; ++frame) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) return;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!resources || frame % 16 == 0) {
                if (frame % 256 == 0 && DeleteFileA(heartbeat.c_str()))
                    deadline = GetTickCount64() + 300000;
                auto key = request();
                if (!key.empty()) {
                    load(key);
                    deadline = GetTickCount64() + 300000;
                }
            }
            if (resources) play(); else Sleep(5);
        }
        throw std::runtime_error("frame playback timed out");
    }
    ~Playback() {
        clearFrame();
        chain.Reset();
        factory.Reset();
        if (window) DestroyWindow(window);
    }
};

// The sibling D3D11 runtime can itself import a factory entry point from
// dxgi.dll. Its internal adapter enumeration must use the native objects.
thread_local bool inD3D11Create = false;
struct RuntimeCreate {
    bool previous = std::exchange(inD3D11Create, true);
    ~RuntimeCreate() { inD3D11Create = previous; }
};

template<class F>
HRESULT createFactory(REFIID iid, void** out, F&& call) noexcept {
    if (!out) return E_POINTER;
    *out = nullptr;
    return boundary([&] {
        ComPtr<IUnknown> native;
        HRESULT hr = call(iid, reinterpret_cast<void**>(native.GetAddressOf()));
        if (FAILED(hr)) return hr;
        if (!native) return E_FAIL;
        if (inD3D11Create) {
            *out = native.Detach();
            return hr;
        }
        auto real = query<IDXGIFactory>(native.Get());
        return Factory::wrap(real.Get())->QueryInterface(iid, out);
    });
}

// Never expose a partially initialized object. The caller receives references
// only after the entire recording setup (including the ready marker) succeeds.
template<class F>
HRESULT createDevice(IDXGIAdapter* adapter, IDXGISwapChain** chain, ID3D11Device** device,
                     ID3D11DeviceContext** context, F&& call) noexcept {
    if (device) *device = nullptr;
    if (context) *context = nullptr;
    if (chain) *chain = nullptr;
    return boundary([&]() -> HRESULT {
        auto wrappedAdapter = Adapter::find(adapter);
        if (wrappedAdapter) adapter = wrappedAdapter->real.Get();
        ComPtr<ID3D11Device> real;
        ComPtr<ID3D11DeviceContext> immediate;
        ComPtr<IDXGISwapChain> realChain;
        HRESULT hr;
        {
            RuntimeCreate scope;
            if (!device && !context && !chain) return call(adapter, nullptr, nullptr, nullptr);
            hr = call(adapter, chain ? realChain.GetAddressOf() : nullptr, real.GetAddressOf(),
                      context ? immediate.GetAddressOf() : nullptr);
        }
        if (FAILED(hr)) return hr;
        if (!real) throw std::runtime_error("missing D3D11 device");
        if (!immediate) real->GetImmediateContext(&immediate);
        if (!immediate) throw std::runtime_error("missing D3D11 context");

        const auto mode = variable("DEVBENCH_FRAME_MODE");
        if (mode == "playback") {
            realChain.Reset();
            Playback(real.Get(), immediate.Get()).run();
            return E_ABORT;
        }
        if (mode != "record") throw std::runtime_error("invalid frame mode");

        auto owner = Device::wrap(real.Get(), immediate.Get());
        ComPtr<SwapChain> wrappedChain;
        if (chain) {
            if (!realChain) throw std::runtime_error("missing D3D11 swapchain");
            ComPtr<IDXGIFactory> parent;
            check(realChain->GetParent(IID_PPV_ARGS(&parent)), "swapchain parent");
            wrappedChain = makeProxy<SwapChain>(realChain.Get(), owner.Get(), Factory::wrap(parent.Get()).Get());
        }
        signal("ready", "record");
        if (context) owner->GetImmediateContext(context);
        if (device) *device = owner.Detach();
        if (chain) *chain = wrappedChain.Detach();
        return hr;
    });
}
} // namespace

extern "C" HRESULT WINAPI NdbFactory(REFIID iid, void** out) noexcept {
    return createFactory(iid, out, [](REFIID type, void** result) {
        static auto fn = sibling<decltype(&CreateDXGIFactory)>(L"ndb_dxgi.dll", "CreateDXGIFactory");
        return fn(type, result);
    });
}

extern "C" HRESULT WINAPI NdbFactory1(REFIID iid, void** out) noexcept {
    return createFactory(iid, out, [](REFIID type, void** result) {
        static auto fn = sibling<decltype(&CreateDXGIFactory1)>(L"ndb_dxgi.dll", "CreateDXGIFactory1");
        return fn(type, result);
    });
}

extern "C" HRESULT WINAPI NdbFactory2(UINT flags, REFIID iid, void** out) noexcept {
    return createFactory(iid, out, [&](REFIID type, void** result) {
        static auto fn = sibling<decltype(&CreateDXGIFactory2)>(L"ndb_dxgi.dll", "CreateDXGIFactory2");
        return fn(flags, type, result);
    });
}

extern "C" HRESULT WINAPI D3D11CreateDevice(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type,
        HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT num, UINT sdk,
        ID3D11Device** device, D3D_FEATURE_LEVEL* featureLevel, ID3D11DeviceContext** context) {
    return createDevice(adapter, nullptr, device, context,
        [&](IDXGIAdapter* a, IDXGISwapChain**, ID3D11Device** d, ID3D11DeviceContext** c) {
            static auto fn = sibling<decltype(&D3D11CreateDevice)>(L"ndb_d3d11.dll", "D3D11CreateDevice");
            return fn(a, type, software, flags, levels, num, sdk, d, featureLevel, c);
        });
}

extern "C" HRESULT WINAPI D3D11CreateDeviceAndSwapChain(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type,
        HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT num, UINT sdk,
        const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** chain, ID3D11Device** device,
        D3D_FEATURE_LEVEL* featureLevel, ID3D11DeviceContext** context) {
    return createDevice(adapter, chain, device, context,
        [&](IDXGIAdapter* a, IDXGISwapChain** s, ID3D11Device** d, ID3D11DeviceContext** c) {
            static auto fn = sibling<decltype(&D3D11CreateDeviceAndSwapChain)>(
                L"ndb_d3d11.dll", "D3D11CreateDeviceAndSwapChain");
            return fn(a, type, software, flags, levels, num, sdk, desc, s, d, featureLevel, c);
        });
}
