// Exercise the real adapter with mock COM vtables and a virtual clock.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cassert>
#include <cstdio>
static unsigned polls, windows;
static bool failWrap;
#include "commands.hpp"
static ID3D11DeviceContext* maybeWrap(ID3D11DeviceContext* real) {
    if (!failWrap) return wrapContext(real);
    real->Release();
    return nullptr;
}
#define wrapContext maybeWrap
#define CreateWindowExW(...) (++windows, reinterpret_cast<HWND>(1))
void noChain();
#define DestroyWindow(...) (noChain(), --windows)
bool pump(MSG* msg) {
    ++polls;
    if (polls == 255) {
        auto f = fopen("frame.heartbeat", "wb");
        assert(f);
        fclose(f);
    }
    msg->message = WM_QUIT;
    return polls == 301;
}
#define PeekMessageW(msg,...) pump(msg)
#define Sleep(...) ((void)0)
#define GetTickCount64() (ULONGLONG(1120) * polls)
#include "proxy.cpp"
#undef wrapContext

void setup();
void noLeaks();
extern ID3D11Device device;
extern ID3D11DeviceContext context;
extern unsigned presents, presents1, tests, colors, mapped, unmapped, pitch, creates, immediateGets;
extern bool badChain, nullMap, rejectColor, noDevice, activePred, expectPred, playback;
extern BOOL predValue;
extern unsigned switches, playbackPresents;
extern IDXGIFactory7 factory;
HRESULT createMock(IDXGIAdapter*,IDXGISwapChain**,ID3D11Device**,ID3D11DeviceContext**);
HRESULT createFactoryMock(REFIID, void**);
bool file(const char* path) { return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES; }
template<class A, class B> bool same(A* a, B* b) {
    return query<IUnknown>(a).Get() == query<IUnknown>(b).Get();
}
int main(int argc, char** argv) {
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    setup();
    assert(SetEnvironmentVariableA("DEVBENCH_FRAME_DIR", "."));
    assert(SetEnvironmentVariableA("DEVBENCH_FRAME_MODE", "record"));
    assert(!file("frame.ready"));
    ID3D11Device* d = &device;
    ID3D11DeviceContext* c = &context;
    IDXGISwapChain* sc = reinterpret_cast<IDXGISwapChain*>(1);
    auto failed = [](auto... args) {
        ComPtr<IDXGIFactory> internal;
        assert(createFactory(IID_PPV_ARGS(&internal),createFactoryMock) == S_OK && internal.Get()==&factory);
        createMock(args...); return E_FAIL;
    };
    assert(createDevice(nullptr,&sc,&d,&c,failed) == E_FAIL && !sc && !d && !c);
    noLeaks();
    auto throws = [](auto... args) -> HRESULT { createMock(args...); throw 1; };
    assert(createDevice(nullptr,&sc,&d,&c,throws) == E_FAIL && !sc && !d && !c);
    noLeaks();
    failWrap = true;
    assert(createDevice(nullptr,&sc,&d,&c,createMock) == E_OUTOFMEMORY && !sc && !d && !c);
    noLeaks();
    failWrap = false;
    assert(CreateDirectoryA("frame.ready.tmp", nullptr));
    assert(createDevice(nullptr,&sc,&d,&c,createMock) == E_FAIL && !sc && !d && !c);
    assert(RemoveDirectoryA("frame.ready.tmp"));
    noLeaks();
    assert(DeleteFileA("frame.fail"));
    assert(createDevice(nullptr,&sc,&d,&c,createMock) == S_OK && sc && d && c);
    assert(d != &device && c != &context);
    ID3D11Device* got = nullptr;
    assert(sc->GetDevice(IID_PPV_ARGS(&got)) == S_OK && d == got);
    got->Release(); sc->Release(); d->Release();
    c->GetDevice(&got);
    assert(got && got != &device);
    ID3D11DeviceContext* again;
    got->GetImmediateContext(&again);
    assert(again == c); again->Release(); c->Release(); got->Release();
    noLeaks();
    {
        ComPtr<IDXGIFactory7> f;
        assert(createFactory(IID_PPV_ARGS(&f),createFactoryMock) == S_OK);
        ComPtr<IDXGIAdapter1> a;
        assert(f->EnumAdapters1(0,&a) == S_OK);
        assert(createDevice(a.Get(),nullptr,&d,nullptr,createMock) == S_OK && d != &device && immediateGets == 1);
        d->GetImmediateContext(&c);
        assert(c && c != &context);
        c->GetDevice(&got);
        assert(got == d); got->Release();
        auto x = query<IDXGIDevice4>(d);
        assert(x && same(d,x.Get()) && !query<ID3D11Device1>(d));
        ComPtr<IDXGIAdapter> a2;
        assert(x->GetAdapter(&a2) == S_OK && same(a.Get(),a2.Get()));
        ComPtr<IDXGIFactory2> f2;
        assert(a2->GetParent(IID_PPV_ARGS(&f2)) == S_OK && same(f.Get(),f2.Get()));
        assert(f2->CreateSwapChain(x.Get(),nullptr,&sc) == S_OK);
        assert(sc->GetDevice(IID_PPV_ARGS(&got)) == S_OK && got == d);
        got->Release(); sc->Release();
        ComPtr<IDXGISwapChain1> chain;
        assert(f2->CreateSwapChainForComposition(x.Get(),nullptr,nullptr,&chain) == S_OK);
        assert(chain->GetDevice(IID_PPV_ARGS(&got)) == S_OK && got == d);
        got->Release(); chain.Reset();
        rejectColor=true;
        assert(f2->CreateSwapChainForCoreWindow(d,nullptr,nullptr,nullptr,&chain) == S_OK);
        assert(!query<IDXGISwapChain3>(chain.Get())); chain.Reset();
        rejectColor=false;
        badChain=true;
        assert(f2->CreateSwapChainForHwnd(d,nullptr,nullptr,nullptr,nullptr,&chain)==E_FAIL && !chain);
        badChain=false;
        assert(f2->CreateSwapChainForHwnd(d,nullptr,nullptr,nullptr,nullptr,&chain)==S_OK && creates==5);
        auto v3 = query<IDXGISwapChain3>(chain.Get());
        assert(v3 && same(chain.Get(),v3.Get()) && !query<IDXGISwapChain4>(v3.Get()));
        assert(v3->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709)==S_OK && colors==1);
        ComPtr<IDXGIFactory> parent;
        assert(v3->GetParent(IID_PPV_ARGS(&parent))==S_OK && same(f.Get(),parent.Get()));
        x.Reset(); d->Release();
        assert(v3->GetDevice(IID_PPV_ARGS(&got))==S_OK && got==d);
        got->Release();
        signal("request","one");
        assert(chain->Present(0,DXGI_PRESENT_TEST)==S_OK && file("frame.request"));
        assert(chain->Present(0,0)==S_OK && !file("frame.request") && !file("frame.fail"));
        assert(v3->Present1(0,DXGI_PRESENT_TEST,nullptr)==S_OK && !file("frame.done") && !file("frame.fail"));
        c->Draw(3,0);
        activePred=expectPred=true;
        predValue=TRUE;
        assert(v3->Present1(0,0,nullptr)==S_OK && file("frame.done") && !file("frame.fail"));
        assert(activePred && switches==2);
        activePred=expectPred=false;
        assert(tests == 2 && presents == 2 && presents1 == 2 && mapped==1 && unmapped==1);
        assert(file("one.ndb") && file("one.ndb.ppm") && !file("one.ndb.tmp") && !file("one.ndb.ppm.tmp"));
        FILE* ppm = fopen("one.ndb.ppm","rb"); assert(ppm);
        assert(!fseek(ppm,-3,SEEK_END) && ftell(ppm)==2560*1440*3+17-3);
        assert(fgetc(ppm)==0x10 && fgetc(ppm)==0x20 && fgetc(ppm)==0x40); fclose(ppm);
        assert(DeleteFileA("frame.done"));
        for (int i=0; i!=3; ++i) {
            nullMap = i == 0;
            pitch = i==1 ? 1 : i==2 ? UINT_MAX : 2560*4;
            signal("request","bad");
            assert(chain->Present1(0,0,nullptr)==S_OK && !file("frame.request"));
            c->Draw(3,0);
            activePred=expectPred=true;
            predValue=i % 2;
            assert(chain->Present(0,0)==S_OK && file("frame.fail") && !file("frame.done"));
            assert(activePred);
            activePred=expectPred=false;
            assert(!file("bad.ndb") && !file("bad.ndb.tmp") && !file("bad.ndb.ppm") && !file("bad.ndb.ppm.tmp"));
            assert(DeleteFileA("frame.fail"));
        }
        assert(mapped==4 && unmapped==4);
        signal("request","resize");
        assert(chain->Present(0,0)==S_OK && !file("frame.request"));
        assert(chain->ResizeBuffers(0,0,0,DXGI_FORMAT_UNKNOWN,0)==S_OK && file("frame.fail"));
        assert(DeleteFileA("frame.fail"));
        signal("request","teardown");
        assert(chain->Present(0,0)==S_OK && !file("frame.request"));
        c->Release();
    }
    noLeaks();
    assert(SetEnvironmentVariableA("DEVBENCH_FRAME_MODE", "playback"));
    playback=true;
    signal("request","one");
    signal("heartbeat","");
    assert(createDevice(nullptr,&sc,&d,&c,createMock)==E_ABORT && !d && !sc && !c);
    assert(file("frame.done") && playbackPresents==332);
    assert(!file("frame.heartbeat") && !file("frame.fail") && !windows);
    noLeaks();
    std::puts("PASS: wrapper lifetime, identity, creation failures, mixed Present, test flags, reference, predication, playback and watchdog cleanup");
    if (argc == 2) {
        auto done = std::fopen(argv[1], "wb");
        if (!done || std::fputs("ok", done) < 0 || std::fclose(done)) return 1;
    }
}
