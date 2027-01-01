// x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -static -Ireplay
//   replay/{resources,commands}.cpp replay/tests/commands*.cpp -ldxguid -luuid -o commands.exe
#include "../commands.hpp"
#include "resources.hpp"

#include <cassert>
#include <cstring>
#include <stdexcept>
#include <vector>

void preparePlayback();
void prepareBoundary(bool play);
ULONG liveReferences();
const char* queryCalls();
ID3D11Texture2D* testTexture(DXGI_FORMAT format);
void enablePredicate();
void checkPredicate();
void failUpload(bool fail);
void checkWrite(BYTE fill, BYTE sixth);

template<class Fn> void rejects(Fn fn, const char* text = "") {
    try { fn(); }
    catch (const std::runtime_error& e) { assert(std::strstr(e.what(), text)); return; }
    assert(false && "bad command stream accepted");
}

void runCommands(ID3D11Device* device, ID3D11DeviceContext* real, ID3D11Buffer* buffer,
                 ID3D11Buffer* alias) {
    auto proxy = wrapContext(real);
    assert(proxy && proxy != real && wrapContext(proxy) == proxy);
    real->AddRef();
    auto again = wrapContext(real);
    assert(again == proxy);
    again->Release();
    IUnknown* identity{};
    assert(proxy->QueryInterface(IID_PPV_ARGS(&identity)) == S_OK && identity == proxy);
    identity->Release();
    assert(proxy->QueryInterface(__uuidof(ID3D11Buffer), (void**)&identity) == E_NOINTERFACE && !identity);

    Resources capture(device, real, nullptr);
    startCommands(capture, real);
    D3D11_MAPPED_SUBRESOURCE map{};
    assert(proxy->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &map) == S_OK);
    std::memset(map.pData, 0x7f, 16);
    proxy->Unmap(buffer, 0);
    assert(proxy->Map(alias, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &map) == S_OK);
    static_cast<BYTE*>(map.pData)[6] = 0x12;
    enablePredicate();
    proxy->Unmap(buffer, 0);
    checkPredicate();
    UINT strides[]{8, 0}, offsets[]{0, 3};
    ID3D11Buffer* buffers[]{buffer, nullptr};
    proxy->IASetVertexBuffers(4, 2, buffers, strides, offsets);
    ID3D11UnorderedAccessView* uav{};
    UINT explicitCount = 42;
    proxy->OMSetRenderTargetsAndUnorderedAccessViews(~0u, nullptr, nullptr, 6, 1, &uav, &explicitCount);
    D3D11_BOX box{2, 0, 0, 5, 1, 1};
    char src[] = "box";
    proxy->UpdateSubresource(buffer, 0, &box, src, 0, 0);
    proxy->DrawIndexed(19, 7, -5);
    proxy->VSSetConstantBuffers(3, 2, nullptr);
    proxy->PSSetShaderResources(3, 2, nullptr);
    proxy->PSSetSamplers(3, 2, nullptr);
    proxy->IASetVertexBuffers(3, 2, nullptr, nullptr, nullptr);
    proxy->SOSetTargets(2, nullptr, nullptr);
    proxy->OMSetRenderTargets(2, nullptr, nullptr);
    proxy->CSSetUnorderedAccessViews(3, 2, nullptr, nullptr);
    proxy->OMSetRenderTargetsAndUnorderedAccessViews(2, nullptr, nullptr, 3, 2, nullptr, nullptr);
    for (auto empty : {D3D11_BOX{4,0,0,4,1,1}, D3D11_BOX{0,2,0,1,1,1}, D3D11_BOX{0,0,0,1,1,0}})
        proxy->UpdateSubresource(buffer, 0, &empty, nullptr, 0, 0);
    strides[0] = offsets[1] = explicitCount = box.left = 0;
    src[0] = 0;
    buffers[0] = nullptr;

    FILE* file = std::tmpfile();
    assert(file);
    std::fputc(42, file);
    stopCommands(file);
    long end = std::ftell(file);
    capture.write(file);
    std::fseek(file, end, SEEK_SET);
    Resources replay(device, real, nullptr);
    replay.read(file);
    std::rewind(file);
    assert(std::fgetc(file) == 42);
    readCommands(replay, file);
    assert(std::ftell(file) == end);
    for (int i = 0; i < 2; ++i) {
        preparePlayback();
        playCommands(real);
    }
    resetCommands();
    rejects([&] { playCommands(real); });

    std::vector<BYTE> stream(end - 1);
    std::fseek(file, 1, SEEK_SET);
    assert(std::fread(stream.data(), 1, stream.size(), file) == stream.size());
    std::fclose(file);
    auto malformed = [&](size_t n, size_t offset = 0, UINT patch = 0) {
        auto copy = stream;
        if (patch) std::memcpy(copy.data() + offset, &patch, sizeof patch);
        auto f = std::tmpfile();
        assert(f && std::fwrite(copy.data(), 1, n, f) == n);
        std::rewind(f);
        rejects([&] { readCommands(replay, f); });
        rejects([&] { playCommands(real); });
        std::fclose(f);
    };
    malformed(0);
    malformed(11);
    malformed(stream.size() - 1);
    // Header, first opcode, nullable input layout ID, and wrong COM type.
    for (size_t offset : {0, 4, 8, 12, 20}) malformed(stream.size(), offset, ~0u);
    malformed(stream.size(), 20, 1);
    // Exaggerated vertex count must be rejected before allocating any array.
    malformed(stream.size(), 56, ~0u);
    startCommands(capture, real);
    rejects([&] { stopCommands(nullptr); }, "no immediate-context commands");
    startCommands(capture, real);
    proxy->ExecuteCommandList(nullptr, FALSE);
    rejects([&] { stopCommands(nullptr); }, "ExecuteCommandList");
    startCommands(capture, real);
    proxy->PSSetShader(nullptr, nullptr, 1);
    rejects([&] { stopCommands(nullptr); }, "PSSetShader");
    resetCommands();
    prepareBoundary(false);
    // Two frame edges. One upload starts before capture, the other finishes
    // after capture. No GPU copy may be attempted while either is mapped.
    Resources edge(device, real, nullptr);
    auto before = liveReferences();
    assert(proxy->Map(alias, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &map) == S_OK);
    assert(liveReferences() == before + 1);
    startCommands(edge, real);
    static_cast<BYTE*>(map.pData)[6] = 0x7b;
    proxy->Unmap(buffer, 0);
    assert(liveReferences() == before + 1); // Only the resource table retains it.
    assert(proxy->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &map) == S_OK);
    file = std::tmpfile();
    assert(file);
    stopCommands(file);
    proxy->Unmap(alias, 0);
    assert(liveReferences() == before + 1);
    end = std::ftell(file);
    edge.write(file);
    std::fseek(file, end, SEEK_SET);
    Resources target(device, real, nullptr);
    target.read(file);
    std::rewind(file);
    readCommands(target, file);
    prepareBoundary(true);
    playCommands(real);
    resetCommands();
    // The final CMD1 pair contains a complete discard. A legacy range-only
    // first Map would overwrite bytes still in use by the previous replay.
    constexpr long pairSize = 8 * sizeof(UINT) + 16;
    assert(!std::fseek(file, end - pairSize + 3 * sizeof(UINT), SEEK_SET));
    UINT noOverwrite = D3D11_MAP_WRITE_NO_OVERWRITE;
    assert(std::fwrite(&noOverwrite, sizeof noOverwrite, 1, file) == 1);
    std::rewind(file);
    rejects([&] { readCommands(target, file); }, "without a prior buffer discard");
    std::fclose(file);
    proxy->Release();
}

// Keep both tables alive while checking the loaded actions and wire data.
struct RoundTrip {
    Resources from, to;
    std::unique_ptr<FILE, decltype(&std::fclose)> file{std::tmpfile(), &std::fclose};

    RoundTrip(ID3D11Device* device, ID3D11DeviceContext* real)
        : from(device, real, nullptr), to(device, real, nullptr) {
        assert(file);
        prepareBoundary(false);
        startCommands(from, real);
    }
    ~RoundTrip() { resetCommands(); }

    void load() {
        auto f = file.get();
        stopCommands(f);
        auto end = std::ftell(f);
        from.write(f);
        std::fseek(f, end, SEEK_SET);
        to.read(f);
        std::rewind(f);
        readCommands(to, f);
        preparePlayback();
    }
};

void runExtraCommands(ID3D11Device* device, ID3D11DeviceContext* real, ID3D11Buffer* buffer,
                      ID3D11Buffer* cpu, ID3D11Query* query) {
    auto proxy = wrapContext(real);
    D3D11_MAPPED_SUBRESOURCE map{};
    {
        RoundTrip frame(device, real);
        const UINT flags = D3D11_MAP_FLAG_DO_NOT_WAIT;
        assert(proxy->Map(cpu, 0, D3D11_MAP_WRITE, flags, &map) == DXGI_ERROR_WAS_STILL_DRAWING);
        assert(proxy->Map(cpu, 0, D3D11_MAP_WRITE, flags, &map) == S_OK);
        std::memset(map.pData, 0x97, 16);
        proxy->Unmap(cpu, 0);
        frame.load();
        playCommands(real);
        checkWrite(0x97, 0x97);
    }
    {
        // Even when the first upload in this frame appends to an existing
        // buffer, each replay must discard and restore all untouched bytes.
        RoundTrip frame(device, real);
        assert(proxy->Map(buffer, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &map) == S_OK);
        static_cast<BYTE*>(map.pData)[6] = 0x7b;
        proxy->Unmap(buffer, 0);
        frame.load();
        for (int i = 0; i < 2; ++i) {
            playCommands(real);
            checkWrite(0x56, 0x7b);
        }
    }
    {
        RoundTrip frame(device, real);
        assert(proxy->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &map) == S_OK);
        failUpload(true);
        enablePredicate();
        proxy->Unmap(buffer, 0);
        checkPredicate();
        failUpload(false);
        rejects([&] { stopCommands(nullptr); }, "cannot read staged upload");
    }
    assert(liveReferences() == 1);
    {
        RoundTrip frame(device, real);
        UINT64 result = 0;
        auto poll = [&] {
            assert(proxy->GetData(query, nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_FALSE);
        };
        poll(); // The producing End was in an earlier frame.
        proxy->Begin(query);
        proxy->End(query);
        poll();
        assert(proxy->GetData(query, &result, sizeof result, 0) == S_OK && result == 42);
        proxy->Begin(query);
        poll(); // This Begin invalidated the earlier End.
        proxy->End(query);
        poll();
        assert(!std::strcmp(queryCalls(), "pBEpPBpEp"));
        frame.load();
        playCommands(real);
        assert(!std::strcmp(queryCalls(), "pBEpPBpEpBEpPBEp"));
        auto f = frame.file.get();
        assert(!std::fseek(f, -long(sizeof(UINT)), SEEK_CUR));
        UINT badFlags = 2;
        assert(std::fwrite(&badFlags, sizeof badFlags, 1, f) == 1);
        std::rewind(f);
        rejects([&] { readCommands(frame.to, f); }, "bad GetData flags");
    }
    {
        RoundTrip frame(device, real);
        assert(proxy->GetData(query, nullptr, 0, 2) == E_INVALIDARG);
        rejects([&] { stopCommands(nullptr); }, "bad GetData flags");
    }
    for (auto format : {DXGI_FORMAT_BC1_UNORM, DXGI_FORMAT_R1_UNORM, DXGI_FORMAT_R8G8_B8G8_UNORM,
                        DXGI_FORMAT_G8R8_G8B8_UNORM, DXGI_FORMAT_YUY2}) {
        RoundTrip frame(device, real);
        auto texture = testTexture(format);
        const bool bc = format == DXGI_FORMAT_BC1_UNORM;
        const D3D11_BOX block{0,0,0,4,4,1};
        char data[] = "abcdefghijkl----mnopqrstuvwx";
        proxy->UpdateSubresource(texture, bc ? 3 : 0, bc ? &block : nullptr, data, 16, 0);
        std::memset(data, 0, sizeof data);
        frame.load();
        playCommands(real);
    }
    {
        RoundTrip frame(device, real);
        auto texture = testTexture(DXGI_FORMAT_R8_UNORM);
        proxy->SetResourceMinLOD(texture, 1.0f);
        frame.load();
        frame.to.prepareReplay(); // An immutable texture must not need a texel backup.
        auto restored = frame.to.get<ID3D11Texture2D>(frame.from.id(texture));
        for (int i = 0; i < 2; ++i) {
            frame.to.restart();
            assert(real->GetResourceMinLOD(restored) == 0.0f);
            playCommands(real);
            assert(real->GetResourceMinLOD(restored) == 1.0f);
        }
    }
    {
        // A nonzero clamp at capture start cannot silently replay as zero.
        RoundTrip frame(device, real);
        auto texture = testTexture(DXGI_FORMAT_R8_UNORM);
        proxy->SetResourceMinLOD(texture, 0.0f);
        rejects([&] { stopCommands(nullptr); }, "nonzero initial resource LOD clamp");
    }
    // Dropping the last context proxy while a map is open must release its
    // identity. The real context still belongs to the test's caller here.
    prepareBoundary(false);
    real->AddRef();
    assert(proxy->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &map) == S_OK);
    assert(liveReferences() == 2);
    proxy->Release();
    assert(liveReferences() == 1);
    real->Unmap(buffer, 0);
    real->Release();
    std::puts("D3D11 frame command capture, playback and validation passed");
}
