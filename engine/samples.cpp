// DevBench Linux diagnostic for the pinned Steam build. Count user-mode
// instruction pointer samples in fixed ranges. No game memory reads, raw
// addresses, register contents or stack contents enter the recording.
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
struct Region {
    const char* name;
    uint32_t first, end;
    uint64_t count = 0;
};
Region sites[] = {
    {"flush_input", 0x2554f0, 0x2555ac}, {"flush_shaders", 0x2555ac, 0x2555f1},
    {"flush_bindings", 0x2555f1, 0x2556f5}, {"draw_wrappers", 0x256cf0, 0x257220},
    {"serial_dispatch", 0x24e8a0, 0x24e947}, {"depth_copy", 0x256250, 0x2562ea},
    {"shadow_casters", 0x848890, 0x8489a0}, {"shadow_matrices", 0x78f6e0, 0x78f702},
    {"shadow_cascade_select", 0x7893b0, 0x7893de}, {"shadow_enqueue", 0x77c780, 0x77c7ae},
    {"force_field_loop", 0x1cd940, 0x1cd9da}, {"camera_loop", 0x724e10, 0x724f00},
    {"sphere_dispatch", 0x7c2db0, 0x7c2e80}, {"string_hash_all", 0x28ecc0, 0x28ee3c},
    {"intern_all", 0x150e70, 0x150fbe}, {"intern_release_all", 0x150c60, 0x150cf4},
    {"dlc_installed_primary", 0x76347a, 0x7634c9}, {"dlc_installed_secondary", 0x7635f8, 0x763636},
    {"playgo_done", 0x7637b0, 0x76383f}, {"limiter_loop", 0x24a380, 0x24a3c6}
};
constexpr uint64_t period = 100003; // thread CPU nanoseconds
constexpr size_t pages = 8;
uint64_t total = 0, game = 0, lost = 0;

[[noreturn]] void invalid(const char* label) {
    std::fprintf(stderr, "%s\n", label);
    std::exit(1);
}

[[noreturn]] void error(const char* label) {
    std::perror(label);
    std::exit(1);
}

struct Ring {
    int fd;
    perf_event_mmap_page* meta;
    size_t size;
    void drain(uint64_t image) const {
        const auto* data = reinterpret_cast<const uint8_t*>(meta) + meta->data_offset;
        const uint64_t head = __atomic_load_n(&meta->data_head, __ATOMIC_ACQUIRE);
        auto tail = meta->data_tail;
        if (head - tail > size) invalid("perf overflow");
        while (tail < head) {
            // Records and every field read here are 8-byte aligned.
            auto read = [&](size_t offset, auto& value) {
                std::memcpy(&value, data + (tail + offset) % size, sizeof(value));
            };
            perf_event_header header{};
            read(0, header);
            if (header.size < sizeof(header) || header.size % 8 || header.size > head - tail)
                invalid("invalid perf record");
            if (header.type == PERF_RECORD_SAMPLE && header.size == 16) {
                uint64_t ip;
                read(8, ip);
                ++total;
                const auto rva = ip - image;
                if (rva >= 0x1000 && rva < 0xc1b000) ++game;
                for (auto& site : sites)
                    if (rva >= site.first && rva < site.end) ++site.count;
            } else if (header.type == PERF_RECORD_LOST && header.size >= 24) {
                uint64_t n;
                read(16, n);
                lost += n;
            } else if (header.type == PERF_RECORD_THROTTLE || header.type == PERF_RECORD_LOST_SAMPLES) {
                invalid("perf throttled");
            }
            tail += header.size;
        }
        __atomic_store_n(&meta->data_tail, tail, __ATOMIC_RELEASE);
    }
};
}

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const auto pid = std::stoi(argv[1]);
    const int ms = std::stoi(argv[2]);
    if (pid <= 0 || ms < 1000 || ms > 60000) return 2;
    const auto root = std::string("/proc/") + std::to_string(pid);
    std::ifstream maps(root + "/maps");
    uint64_t image = 0;
    for (std::string line; std::getline(maps, line);) {
        if (!line.ends_with("/NieRAutomata.exe")) continue;
        unsigned long long start, offset;
        if (std::sscanf(line.c_str(), "%llx-%*s %*s %llx", &start, &offset) == 2 && !offset &&
            !(start & 0xffff) && (!image || start < image))
            image = start;
    }
    if (!image) return std::fputs("Missing mapped Steam image\n", stderr), 1;
    const auto page = size_t(sysconf(_SC_PAGESIZE));
    std::vector<Ring> rings;
    for (const auto& entry : std::filesystem::directory_iterator(root + "/task")) {
        const int tid = std::stoi(entry.path().filename());
        perf_event_attr attr{};
        attr.size = sizeof(attr);
        attr.type = PERF_TYPE_SOFTWARE;
        attr.config = PERF_COUNT_SW_TASK_CLOCK;
        attr.sample_period = period;
        attr.sample_type = PERF_SAMPLE_IP;
        attr.disabled = attr.exclude_kernel = attr.exclude_hv = 1;
        const int fd = syscall(SYS_perf_event_open, &attr, tid, -1, -1, PERF_FLAG_FD_CLOEXEC);
        if (fd < 0 && errno == ESRCH) continue;
        if (fd < 0) error("open thread CPU clock");
        auto* mem = mmap(nullptr, (pages+1)*page, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (mem == MAP_FAILED) error("map thread CPU clock");
        auto* meta = static_cast<perf_event_mmap_page*>(mem);
        if (meta->data_offset != page || meta->data_size != pages*page) invalid("perf ring layout");
        rings.push_back({fd, meta, page * pages});
    }
    using namespace std::chrono;
    for (const auto& r : rings)
        if (ioctl(r.fd, PERF_EVENT_IOC_ENABLE, 0)) error("enable thread CPU clock");
    const auto start = steady_clock::now();
    do {
        usleep(10000);
        for (const auto& r : rings) r.drain(image);
    } while (steady_clock::now() - start < milliseconds(ms));
    for (const auto& r : rings) {
        if (ioctl(r.fd, PERF_EVENT_IOC_DISABLE, 0)) error("disable thread CPU clock");
        r.drain(image);
        munmap(r.meta, (pages+1)*page);
        close(r.fd);
    }
    const auto elapsed = duration_cast<microseconds>(steady_clock::now() - start).count();
    if (!game || lost) return std::fputs("Empty or lossy engine samples\n", stderr), 1;
    std::printf("{\"threads\":%zu,\"elapsed_us\":%llu,\"period_ns\":%llu,\"total\":%llu,\"game\":%llu,\"lost\":0",
        rings.size(), (unsigned long long)elapsed, (unsigned long long)period,
        (unsigned long long)total, (unsigned long long)game);
    for (const auto& s : sites) std::printf(",\"%s\":%llu", s.name, (unsigned long long)s.count);
    std::puts("}");
}
