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

template<class Fn> void rejects(Fn fn, const char* text = "") {
    try { fn(); }
    catch (const std::runtime_error& e) { assert(std::strstr(e.what(), text)); return; }
    assert(false && "bad command stream accepted");
}

void runCommands(ID3D11Device* device, ID3D11DeviceContext* real, ID3D11Buffer* buffer) {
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
    assert(proxy->Map(buffer, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &map) == S_OK);
    static_cast<BYTE*>(map.pData)[6] = 0x12;
    proxy->Unmap(buffer, 0);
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
    assert(proxy->Map(buffer, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &map) == S_OK);
    std::memset(map.pData, 0x56, 16);
    startCommands(edge, real);
    static_cast<BYTE*>(map.pData)[6] = 0x7b;
    proxy->Unmap(buffer, 0);
    assert(proxy->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &map) == S_OK);
    file = std::tmpfile();
    assert(file);
    stopCommands(file);
    proxy->Unmap(buffer, 0);
    end = std::ftell(file);
    edge.write(file);
    std::fseek(file, end, SEEK_SET);
    Resources target(device, real, nullptr);
    target.read(file);
    std::rewind(file);
    readCommands(target, file);
    std::fclose(file);
    prepareBoundary(true);
    playCommands(real);
    resetCommands();
    proxy->Release();
    std::puts("D3D11 frame command capture, playback and validation passed");
}
