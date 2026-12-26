// Independent Linux x86-64 ABI consumer of the optimized Blood lookup.
// No Vulkan SDK, loader, display or renderer is needed.
#include <array>
#include <atomic>
#include <barrier>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <thread>

extern "C" {
alignas(64) uint64_t db_registry[16]{};
uint64_t db_idle_target(uint64_t command, uint32_t op, uint64_t counter);
}

namespace {
constexpr uint32_t draw = 27, indexed = 28, dispatch = 35, barrier = 37;
constexpr unsigned workers = 4, iterations = 50000;
constexpr uint64_t key = 123;

struct Device {
    uint64_t header[24]{};
    uint64_t table[72]{};
    uint32_t lines[16][16]{};
};
static_assert(offsetof(Device, lines) == 768);
alignas(64) Device node;

// Bits 6..9 and 12..15 are zero, so all four buffers hash to line zero.
struct alignas(65536) Command { uint64_t device = key; };
Command buffers[workers];
}

int main() {
    auto& active = db_registry[10];
    db_registry[11] = reinterpret_cast<uint64_t>(&node);
    for (auto op : {draw, indexed, dispatch, barrier}) node.table[op] = 1000 + op;
    auto first = reinterpret_cast<uint64_t>(&buffers[0]);
    assert(!db_idle_target(0, draw, 0));
    assert(!db_idle_target(first, draw, 0));  // Recording, idle key withdrawn.
    std::atomic_ref(active).store(key + 1, std::memory_order_release);
    assert(!db_idle_target(first, draw, 0));  // Other device.
    std::atomic_ref(active).store(key, std::memory_order_release);
    assert(!db_idle_target(first, 29, 0));    // Missing driver function.
    assert(db_idle_target(first, barrier, 8) == 1000 + barrier);
    for (auto& line : node.lines) for (auto n : line) assert(n == 0);

    std::barrier start(workers + 1);
    std::array<std::thread, workers> threads;
    std::atomic<unsigned> done{};
    for (unsigned i = 0; i < workers; ++i) {
        threads[i] = std::thread([&, i] {
            auto cmd = reinterpret_cast<uint64_t>(&buffers[i]);
            start.arrive_and_wait();
            for (unsigned j = 0; j < iterations; ++j) {
                assert(db_idle_target(cmd, draw, 0) == 1000 + draw);
                assert(db_idle_target(cmd, indexed, 4) == 1000 + indexed);
                assert(db_idle_target(cmd, dispatch, 8) == 1000 + dispatch);
            }
            ++done;
        });
    }
    std::array<uint64_t, 3> sums{};
    auto present = [&] {
        for (unsigned i = 0; i < sums.size(); ++i)
            sums[i] += std::atomic_ref(node.lines[0][i]).exchange(0, std::memory_order_relaxed);
    };
    start.arrive_and_wait();
    while (done.load() != workers) {
        present();
        std::this_thread::yield();
    }
    for (auto& t : threads) t.join();
    present();
    for (auto total : sums) assert(total == workers * iterations);
    for (auto& line : node.lines) for (auto n : line) assert(n == 0);
}
