// x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -static replay/resources.cpp
//   replay/tests/resources*.cpp -ldxguid -luuid -o resources-test.exe
#include "../resources.hpp"
#include <cassert>
#include <cstring>

void changeTexture();
void changeFrame();

template<class Fn> void rejects(Fn fn) {
    try { fn(); }
    catch (const std::runtime_error&) { return; }
    assert(false && "bad D3D11 resource stream was accepted");
}

void runTests(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11ShaderResourceView* view,
              ID3D11Texture2D* cube, ID3D11Texture2D* msaa, ID3D11InputLayout* layout,
              ID3D11VertexShader* shader) {
    Resources capture(device, context, nullptr);
    assert(capture.id(nullptr) == 0);
    assert(capture.id(view) == 2 && capture.id(cube) == 1);
    changeTexture();
    assert(capture.id(view) == 2 && capture.id(static_cast<ID3D11Resource*>(cube)) == 1);
    assert(capture.id(msaa) == 3 && capture.omittedAttachments() == 1);
    rejects([&] { capture.id(shader); });
    char code[] = "test", name[] = "POSITION";
    D3D11_INPUT_ELEMENT_DESC element{name, 2, DXGI_FORMAT_R32G32_FLOAT, 0, 0,
                                     D3D11_INPUT_PER_VERTEX_DATA, 0};
    assert(Resources::layout(layout, &element, 1, code, 4));
    assert(Resources::shader(shader, code, 4));
    code[0] = name[0] = '!';
    assert(capture.id(layout) == 4 && capture.id(shader) == 5);

    auto file = std::tmpfile();
    assert(file);
    std::fputc(42, file);
    capture.write(file);
    long end = std::ftell(file);
    std::fputc(43, file);
    std::rewind(file);
    assert(std::fgetc(file) == 42);
    Resources replay(device, context, nullptr);
    replay.read(file);
    assert(std::fgetc(file) == 43 && replay.omittedAttachments() == 1);
    assert(!replay.get<ID3D11Buffer>(0));
    auto restored = replay.get<ID3D11Texture2D>(1);
    assert(restored && restored != cube && restored == replay.get<ID3D11Resource>(1));
    assert(replay.get<ID3D11ShaderResourceView>(2) != view);
    assert(replay.get<ID3D11InputLayout>(4) && replay.get<ID3D11VertexShader>(5));
    rejects([&] { replay.get<ID3D11Buffer>(1); });
    rejects([&] { replay.get<ID3D11Resource>(999); });

    std::vector<BYTE> bytes(end - 1);
    std::fseek(file, 1, SEEK_SET);
    assert(std::fread(bytes.data(), 1, bytes.size(), file) == bytes.size());
    std::fclose(file);
    auto malformed = [&](size_t n, size_t offset = 0, UINT patch = 0) {
        auto copy = bytes;
        if (patch) std::memcpy(copy.data() + offset, &patch, sizeof patch);
        auto f = std::tmpfile();
        assert(f && std::fwrite(copy.data(), 1, n, f) == n);
        std::rewind(f);
        Resources reader(device, context, nullptr);
        rejects([&] { reader.read(f); });
        rejects([&] { reader.get<ID3D11Texture2D>(1); });
        std::fclose(f);
    };
    malformed(0);
    malformed(7);
    malformed(bytes.size() - 1);
    for (size_t offset : {0, 4, 8, 12, 16}) malformed(bytes.size(), offset, ~0u);
    UINT firstSize;
    std::memcpy(&firstSize, bytes.data() + 12, 4);
    // View records may only refer to an earlier resource, never themselves.
    malformed(bytes.size(), 16 + firstSize + 8 + sizeof(D3D11_SHADER_RESOURCE_VIEW_DESC), 2);
}

void runDataTests(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* back,
                  ID3D11Texture2D* replayBack, ID3D11Buffer* buffer, ID3D11Texture3D* volume) {
    Resources capture(device, context, back);
    assert(capture.id(buffer) == 1 && capture.id(volume) == 2 && capture.id(back) == 3);
    auto file = std::tmpfile();
    assert(file);
    capture.write(file);
    std::rewind(file);
    Resources missingBack(device, context, nullptr);
    rejects([&] { missingBack.read(file); });
    std::rewind(file);
    Resources replay(device, context, replayBack);
    replay.read(file);
    assert(replay.get<ID3D11Buffer>(1) && replay.get<ID3D11Texture3D>(2));
    assert(replay.get<ID3D11Texture2D>(3) == replayBack && !replay.omittedAttachments());
    rejects([&] { replay.restart(); });
    replay.use(1, Resources::Access::Discard);
    replay.use(1, Resources::Access::Modify);
    replay.use(2, Resources::Access::Read);
    replay.use(3, Resources::Access::Read);
    replay.use(3, Resources::Access::Modify);
    replay.prepareReplay();
    rejects([&] { replay.prepareReplay(); });
    for (int i = 0; i < 2; ++i) {
        changeFrame();
        replay.restart();
    }
    std::fclose(file);
}

void runBackupTests(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Buffer* live,
                    ID3D11Texture2D* depth) {
    Resources capture(device, context, nullptr);
    assert(capture.id(live) == 1 && capture.id(depth) == 2);
    auto file = std::tmpfile();
    assert(file);
    capture.write(file);
    std::rewind(file);
    Resources replay(device, context, nullptr);
    replay.read(file);
    std::fclose(file);
    replay.use(1, Resources::Access::Read);
    replay.use(1, Resources::Access::Discard);
    replay.use(2, Resources::Access::Modify);
    replay.prepareReplay();
    replay.restart();
    replay.restart();
}

void runReadFailureTests(ID3D11Device* device, ID3D11DeviceContext* context,
                         ID3D11Texture2D* back, ID3D11Buffer* buffer) {
    Resources capture(device, context, back);
    rejects([&] { capture.id(buffer); });
    assert(capture.omittedAttachments() == 0);
    assert(capture.id(back) == 1 && capture.omittedAttachments() == 1);
}
