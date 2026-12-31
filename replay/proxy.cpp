// DevBench only. Recording wraps the public Win64 interfaces used by the game.
// Replay keeps the candidate's real DXGI loader and issues the recorded D3D11
// commands on the title's own device, without advancing gameplay.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dxgi1_2.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstdint>
#include <atomic>
#include <string>
#include <memory>
#include <stdexcept>
#include <cstring>
#include "resources.hpp"
#include "commands.hpp"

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

void signal(const char* name, const std::string& value) {
    const auto path = marker(name);
    const auto tmp = path + ".tmp";
    File f(fopen(tmp.c_str(), "wb"), fclose);
    if (!f || fwrite(value.data(), 1, value.size(), f.get()) != value.size() ||
        fclose(f.release()) || !MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
        throw std::runtime_error("frame signal write");
}

void error(const char* description) noexcept {
    try { signal("fail", description); } catch (...) {}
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
    if (!symbol) throw std::runtime_error(proc);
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

ComPtr<ID3D11Texture2D> getBackBuffer(IDXGISwapChain* chain, FrameHeader& h) {
    ComPtr<ID3D11Texture2D> back;
    check(chain->GetBuffer(0, IID_PPV_ARGS(&back)), "back buffer");
    D3D11_TEXTURE2D_DESC desc{};
    back->GetDesc(&desc);
    if (desc.Width != 2560 || desc.Height != 1440 || desc.SampleDesc.Count != 1)
        throw std::runtime_error("unexpected swapchain extent or samples");
    h.width = desc.Width;
    h.height = desc.Height;
    h.format = desc.Format;
    return back;
}

std::string framePath(const std::string& key) {
    return variable("DEVBENCH_FRAME_DIR") + "/" + key + ".ndb";
}

ID3D11DeviceContext* contextProxy;
ID3D11DeviceContext* immediate;
ID3D11Device* realDevice;
// Bind the actual recorded game image as a separate reference. It is
// independent of the later command-stream playback on either build.
void saveReference(IDXGISwapChain* chain, const std::string& key) {
    FrameHeader format;
    auto back = getBackBuffer(chain, format);
    D3D11_TEXTURE2D_DESC desc{};
    back->GetDesc(&desc);
    if (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM && desc.Format != DXGI_FORMAT_R10G10B10A2_UNORM)
        throw std::runtime_error("unexpected frame format");
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    check(realDevice->CreateTexture2D(&desc, nullptr, &staging), "reference staging");
    immediate->CopyResource(staging.Get(), back.Get());
    D3D11_MAPPED_SUBRESOURCE map{};
    check(immediate->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "reference map");
    struct MapGuard {
        ID3D11Texture2D* texture;
        ~MapGuard() { immediate->Unmap(texture, 0); }
    } guard{staging.Get()};
    File out(fopen((framePath(key) + ".ppm").c_str(), "wb"), fclose);
    if (!out || fprintf(out.get(), "P6\n2560 1440\n255\n") < 0)
        throw std::runtime_error("reference file");
    for (unsigned y = 0; y < desc.Height; ++y) {
        uint8_t rgb[2560 * 3];
        auto bytes = static_cast<uint8_t*>(map.pData) + y * map.RowPitch;
        for (unsigned x = 0; x < desc.Width; ++x) {
            uint32_t px;
            memcpy(&px, bytes + 4 * x, 4);
            for (unsigned k = 0; k < 3; ++k)
                rgb[3*x+k] = desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM ?
                    (px >> (8*k)) & 255 : (((px >> (10*k)) & 1023) * 255 + 511) / 1023;
        }
        if (fwrite(rgb, 1, sizeof(rgb), out.get()) != sizeof(rgb)) throw std::runtime_error("reference row");
    }
    if (fclose(out.release())) throw std::runtime_error("reference close");
}

struct Recording {
    FrameHeader header;
    std::string key;
    std::unique_ptr<Resources> resources;

    Recording(IDXGISwapChain* chain, std::string id) : key(std::move(id)) {
        if (!realDevice || !immediate) throw std::runtime_error("no immediate context");
        auto back = getBackBuffer(chain, header);
        resources = std::make_unique<Resources>(realDevice, immediate, back.Get());
        startCommands(*resources, immediate);
    }
    void finish(IDXGISwapChain* chain) {
        auto path = framePath(key);
        auto tmp = path + ".tmp";
        File file(fopen(tmp.c_str(), "wb"), fclose);
        if (!file || fwrite(&header, sizeof(header), 1, file.get()) != 1)
            throw std::runtime_error("create frame");
        stopCommands(file.get());
        saveReference(chain, key);
        header.resources = _ftelli64(file.get());
        resources->write(file.get());
        header.omitted = resources->omittedAttachments();
        if (header.resources <= int64_t(sizeof(header)) || ferror(file.get()) ||
            _fseeki64(file.get(), 0, SEEK_SET) || fwrite(&header, sizeof(header), 1, file.get()) != 1 ||
            fclose(file.release()) || !MoveFileA(tmp.c_str(), path.c_str()))
            throw std::runtime_error("publish frame");
        signal("done", key);
    }
    ~Recording() { resetCommands(); }
};

template<class Present>
HRESULT capturePresent(IDXGISwapChain* chain, Present present) noexcept {
    static std::unique_ptr<Recording> recording;
    try {
        if (recording) {
            recording->finish(chain);
            recording.reset();
        }
    } catch (const std::exception& e) { recording.reset(); error(e.what()); }
    const HRESULT result = present();
    try {
        if (result == S_OK) {
            auto key = request();
            if (!key.empty()) recording = std::make_unique<Recording>(chain, key);
        }
    } catch (const std::exception& e) { resetCommands(); error(e.what()); }
    return result;
}

template<class T, class Derived>
struct Wrapper : T {
    T* const real;
    std::atomic<ULONG> refs{1};
    explicit Wrapper(T* obj) : real(obj) {}
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refs;
        if (!n) {
            real->Release();
            delete static_cast<Derived*>(this);
        }
        return n;
    }
};

#include "forward.hpp"

class Playback {
    ComPtr<IDXGISwapChain1> chain;
    std::unique_ptr<Resources> resources;
    FrameHeader config;
    HWND window = nullptr;
public:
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
            ComPtr<IDXGIFactory2> factory;
            check(realDevice->QueryInterface(IID_PPV_ARGS(&device)), "query DXGI device");
            check(device->GetAdapter(&adapter), "get adapter");
            check(adapter->GetParent(IID_PPV_ARGS(&factory)), "get factory");
            DXGI_SWAP_CHAIN_DESC1 desc{};
            desc.Width = h.width;
            desc.Height = h.height;
            desc.Format = DXGI_FORMAT(h.format);
            desc.SampleDesc.Count = 1;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_BACK_BUFFER;
            desc.BufferCount = 3;
            desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
            check(factory->CreateSwapChainForHwnd(realDevice, window, &desc, nullptr, nullptr, &chain),
                  "create replay swapchain");
        }
        resetCommands();
        immediate->ClearState();
        immediate->Flush();
        resources.reset();
        auto back = getBackBuffer(chain.Get(), config);
        if (config.format != h.format) throw std::runtime_error("back buffer format mismatch");
        resources = std::make_unique<Resources>(realDevice, immediate, back.Get());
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
        playCommands(immediate);
        check(chain->Present(0, 0), "replay present");
    }
    void run() {
        start();
        auto deadline = GetTickCount64() + 300000;
        for (unsigned frame = 0; GetTickCount64() < deadline; ++frame) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) return;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!resources || frame % 16 == 0) {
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
        resetCommands();
        chain.Reset();
        if (window) DestroyWindow(window);
    }
};
}

extern "C" HRESULT WINAPI NdbFactory(REFIID iid, void** out) noexcept try {
    if (!out) return E_POINTER;
    *out = nullptr;
    auto fn = sibling<decltype(&CreateDXGIFactory)>(L"ndb_dxgi.dll", "CreateDXGIFactory");
    ComPtr<IDXGIFactory2> real;
    HRESULT hr = fn(IID_PPV_ARGS(&real));
    if (FAILED(hr)) return hr;
    auto factory = new Factory(real.Detach());
    hr = factory->QueryInterface(iid, out);
    factory->Release();
    return hr;
} catch (const std::exception& e) { error(e.what()); return E_FAIL; }

extern "C" HRESULT WINAPI D3D11CreateDevice(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type,
        HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT num, UINT sdk,
        ID3D11Device** device, D3D_FEATURE_LEVEL* featureLevel, ID3D11DeviceContext** context) try {
    auto create = sibling<decltype(&D3D11CreateDevice)>(L"ndb_d3d11.dll", "D3D11CreateDevice");
    HRESULT hr = create(adapter, type, software, flags, levels, num, sdk, device, featureLevel, context);
    if (FAILED(hr) || !device || !*device || !context || !*context) return hr;
    realDevice = *device;
    immediate = *context;
    auto mode = variable("DEVBENCH_FRAME_MODE");
    if (mode == "record") {
        contextProxy = wrapContext(immediate);
        wrappedDevice = new Device(realDevice);
        *device = wrappedDevice;
        *context = contextProxy;
        signal("ready", "record");
        return hr;
    }
    if (mode != "playback") throw std::runtime_error("invalid frame mode");
    Playback().run();
    return E_ABORT;
} catch (const std::exception& e) { error(e.what()); return E_FAIL; }
