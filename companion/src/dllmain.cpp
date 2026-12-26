#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <tlhelp32.h>
#include <xinput.h>

#include "offsets.hpp"
#include "control.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

namespace {
HMODULE g_self;

HMODULE realXInput() {
    static std::once_flag once;
    static HMODULE real;
    std::call_once(once, [] {
        char path[MAX_PATH];
        constexpr char suffix[] = "\\xinput1_4.dll";
        UINT n = GetSystemDirectoryA(path, sizeof(path));
        if (!n || n > sizeof(path) - sizeof(suffix)) return;
        std::memcpy(path + n, suffix, sizeof(suffix));
        auto module = LoadLibraryA(path);
        if (module == g_self) FreeLibrary(module);
        else real = module;
    });
    return real;
}

template<class Fn>
Fn resolve(const char* name) {
    auto module = realXInput();
    if (!module) return nullptr;
    auto address = GetProcAddress(module, name);
    Fn fn;
    static_assert(sizeof(fn) == sizeof(address));
    std::memcpy(&fn, &address, sizeof(fn));
    return fn;
}
} // namespace

extern "C" {
DWORD WINAPI XInputGetState(DWORD index, XINPUT_STATE* state) {
    static auto fn = resolve<decltype(&XInputGetState)>("XInputGetState");
    return fn ? fn(index, state) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI XInputSetState(DWORD index, XINPUT_VIBRATION* vibration) {
    static auto fn = resolve<decltype(&XInputSetState)>("XInputSetState");
    return fn ? fn(index, vibration) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI XInputGetCapabilities(DWORD index, DWORD flags, XINPUT_CAPABILITIES* caps) {
    static auto fn = resolve<decltype(&XInputGetCapabilities)>("XInputGetCapabilities");
    return fn ? fn(index, flags, caps) : ERROR_DEVICE_NOT_CONNECTED;
}
void WINAPI XInputEnable(BOOL enable) {
    static auto fn = resolve<decltype(&XInputEnable)>("XInputEnable");
    if (fn) fn(enable);
}
DWORD WINAPI XInputGetBatteryInformation(DWORD index, BYTE type, XINPUT_BATTERY_INFORMATION* battery) {
    static auto fn = resolve<decltype(&XInputGetBatteryInformation)>("XInputGetBatteryInformation");
    return fn ? fn(index, type, battery) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI XInputGetKeystroke(DWORD index, DWORD flags, XINPUT_KEYSTROKE* key) {
    static auto fn = resolve<decltype(&XInputGetKeystroke)>("XInputGetKeystroke");
    return fn ? fn(index, flags, key) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI XInputGetAudioDeviceIds(DWORD index, LPWSTR render, UINT* nr, LPWSTR capture, UINT* nc) {
    static auto fn = resolve<decltype(&XInputGetAudioDeviceIds)>("XInputGetAudioDeviceIds");
    return fn ? fn(index, render, nr, capture, nc) : ERROR_DEVICE_NOT_CONNECTED;
}
}

namespace {
using namespace ndb::offsets;
using std::string;
using Counter = std::int64_t;
using namespace ndb::control;

u8* g_base;
Counter g_frequency;
Counter now() {
    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    return qpc.QuadPart;
}

template<class T> T& at(u32 offset) { return *reinterpret_cast<T*>(g_base + offset); }
template<class Fn, size_t N> Fn engine(const Site<N>& site) {
    return reinterpret_cast<Fn>(g_base + site.rva);
}
Vec3 xyz(const Vec4& v) { return {v.x, v.y, v.z}; }
void writeXYZ(Vec4& dest, Vec3 v) { dest.x = v.x; dest.y = v.y; dest.z = v.z; }

std::mutex g_cameraLock;
CameraState g_camera;
Script g_script;

void hookCameraCommit(CameraPrefix* cam, u32 a, u32 b) {
    const bool mainCamera = cam == &at<CameraPrefix>(rva::camera) &&
                            cam->vtable == g_base + rva::cameraVtable && cam->matrices;
    if (mainCamera) {
        Script script;
        {
            std::lock_guard lock(g_cameraLock);
            script = g_script;
            g_script.once = false;
        }
        if (script.locked || script.once) {
            Pose pose;
            if (ndb_camera(&script.path, double(now() - script.start_qpc) / g_frequency, &pose)) {
                writeXYZ(cam->eye, pose.eye);
                writeXYZ(cam->target, pose.target);
                writeXYZ(cam->up, pose.up);
                engine<abi::CameraUpdate>(code::deriveAngles)(cam);
                engine<abi::SetFov>(code::setFov)(&cam->matrices, pose.fov);
            }
        }
    }
    engine<abi::CameraCommit>(code::cameraCommit)(cam, a, b);
    std::lock_guard lock(g_cameraLock);
    ++g_camera.commits;
    g_camera.tid = GetCurrentThreadId();
    if (mainCamera && cam->matrices) {
        g_camera.pose = {xyz(cam->eye), xyz(cam->target), xyz(cam->up), cam->matrices->fovYRadians};
        g_camera.pitch = cam->pitch;
        g_camera.yaw = cam->yaw;
        g_camera.roll = cam->roll;
        g_camera.distance = cam->distance;
        g_camera.available = true;
    }
}

// This subset can also be sampled while the scheduler skips normal ticks.
// Never follow a game pointer or run an engine predicate on the socket thread.
void phaseStatus(StateSnapshot& s) {
    s.sceneState = at<u32>(rva::sceneState);
    s.phaseState = at<u32>(rva::phaseState);
    s.pending = at<u32>(rva::phasePending);
    s.fadeId = at<i32>(rva::sceneFadeId);
    s.phase = at<Phase>(rva::currentPhase);
    auto requested = at<Phase>(rva::requestedPhase);
    s.loading = s.sceneState != 1 || s.phaseState != 2 ||
                s.phase.group != requested.group ||
                std::strncmp(s.phase.name, requested.name, sizeof(s.phase.name)) ||
                !at<void*>(rva::phaseObject);
    s.title = s.phase.group == 0xf00;
}

PlayerPrefix* controlledPlayer() {
    auto player = engine<abi::PlayerGetter>(code::controlledPlayer)();
    return player && player->vtable == g_base + rva::playerVtable ? player : nullptr;
}

void samplePlayer(StateSnapshot& s) {
    auto p = controlledPlayer();
    s.hasPlayer = p != nullptr;
    if (p) {
        s.position = xyz(p->position);
        s.yaw = p->rotation.y;
        s.velocity = xyz(p->localVelocity);
    }
    auto group = s.phase.group;
    s.gameplay = !s.loading && !s.fading && !s.title && s.hasPlayer &&
                 (group == 0x100 || group == 0x200 || group == 0x300 || group == 0x400);
}

void sampleScene(StateSnapshot& s) {
    phaseStatus(s);
    s.fading = s.fadeId != -1 && !engine<abi::FadePredicate>(code::fadeFinished)(s.fadeId);
    auto obj = at<u8*>(rva::phaseObject);
    if (s.title && obj && *reinterpret_cast<void**>(obj) == g_base + rva::titleVtable &&
        *reinterpret_cast<i32*>(obj + 8) == 0xf00) {
        const auto title = reinterpret_cast<TitlePrefix*>(obj + titleControllerOffset);
        s.titleState = title->state;
        s.titleStep = title->step;
    }
    samplePlayer(s);
    s.width = at<u32>(rva::settingsWidth);
    s.height = at<u32>(rva::settingsHeight);
    s.aa = at<u32>(rva::settingsAA);
    s.smaa = at<u32>(rva::smaa);
    if (at<void*>(rva::device)) {
        using Dimension = u32 (*)(bool);
        s.activeWidth = engine<Dimension>(code::deviceWidth)(false);
        s.activeHeight = engine<Dimension>(code::deviceHeight)(false);
        s.activeAA = engine<u32 (*)()>(code::deviceAA)();
    }
}

enum class Action { Scene, Travel, Teleport, Stabilize };
struct Mutation {
    Action action = Action::Scene;
    i32 group = 0;
    char name[32]{};
    const char* key = nullptr;
    bool pinPlayer = false;
    bool hasPosition = false, hasYaw = false;
    Vec3 position{};
    float yaw = 0;
};

void resetPose(PlayerPrefix* player, Vec3 position, float yaw) {
    alignas(16) Vec4 pos = player->position;
    alignas(16) Vec4 rot = player->rotation;
    writeXYZ(pos, position);
    rot.y = yaw;
    engine<abi::ResetPose>(code::resetPose)(player, &pos, &rot);
}

const char* teleport(const Mutation& command) {
    auto player = controlledPlayer();
    if (!player) return "controlled player unavailable";
    resetPose(player, command.position, command.hasYaw ? command.yaw : player->rotation.y);
    return nullptr;
}

// Simulation-thread only. Never carry a behavior pointer across ticks or
// apply an old destination to a replacement actor or a different phase.
struct PlayerPin {
    bool active = false;
    u32 handle = 0, phaseHash = 0;
    i32 group = 0;
    Vec3 position{};
    float yaw = 0;

    const char* update(ScenePrefix* scene, StateSnapshot& s, const Mutation* request) {
        if (request) active = request->pinPlayer;
        if (!active) return nullptr;
        if (scene != &at<ScenePrefix>(rva::scene)) { active = false; return "scene mismatch"; }
        if (s.loading) { active = false; return "scene loading"; }
        if (s.fading) { active = false; return "scene fading"; }
        if (!s.gameplay) { active = false; return "not in gameplay"; }
        auto player = controlledPlayer();
        const auto current = at<u32>(rva::playerHandle);
        if (!player) { active = false; return "controlled player unavailable"; }
        if (player->action == 0xd3) { active = false; return "player in action 0xd3"; }
        if (!current) { active = false; return "player handle zero"; }
        if (request) {
            handle = current;
            phaseHash = s.phase.hash;
            group = s.phase.group;
            position = request->hasPosition ? request->position : s.position;
            yaw = request->hasYaw ? request->yaw : s.yaw;
        }
        if (handle != current || phaseHash != s.phase.hash || group != s.phase.group) {
            active = false;
            return "player or phase changed";
        }
        const int adjustment = ndb_pin(&position, &s.position, &s.velocity, yaw, s.yaw);
        if (adjustment < 0) {
            active = false;
            return "non-finite player pose";
        }
        // Only a substantial displacement warrants resetting position history.
        if (adjustment == 2) {
            resetPose(player, position, yaw);
            samplePlayer(s);
        } else if (adjustment == 1) {
            writeXYZ(player->position, position);
            player->rotation.y = yaw;
            writeXYZ(player->localVelocity, {});
            samplePlayer(s);
        }
        s.stabilized = active = s.hasPlayer;
        return s.stabilized ? nullptr : "player lost after pose reset";
    }
};

const char* execute(ScenePrefix* scene, const StateSnapshot& state, const Mutation& command) {
    if (scene != &at<ScenePrefix>(rva::scene) || state.loading) return "scene is transitioning";
    if (command.action == Action::Teleport) return teleport(command);
    if (command.action == Action::Scene) {
        return engine<abi::RequestScene>(code::requestScene)(scene, command.group, command.name)
            ? nullptr : "scene request rejected";
    }
    if (at<void*>(rva::fastTravel) != g_base + rva::fastTravelVtable) return "invalid FastTravel object";
    auto hash = engine<abi::HashText>(code::hashText)(command.key);
    HashedString text{engine<abi::InternText>(code::internText)(
        g_base + rva::stringPool, hash, command.key, std::strlen(command.key))};
    if (!text.entry) return "could not intern transporter key";
    bool accepted = engine<abi::Travel>(code::travel)(g_base + rva::fastTravel, &text);
    engine<abi::ReleaseText>(code::releaseText)(&text);
    return accepted ? nullptr : "travel rejected";
}

// One client is serviced at a time. The slot is copied out before running
// engine code. A timeout cancels an unclaimed request, never retries it.
std::mutex g_stateLock;
std::condition_variable g_completed;
StateSnapshot g_state;
enum class Slot { Idle, Queued, Running, Done };
Slot g_slot;
Mutation g_command;
const char* g_failure;
StateSnapshot g_result;

struct Arrival {
    Mutation command;
    Phase origin{};
    ArrivalGate gate;

    bool ready(const StateSnapshot& s) {
        if (!gate.expires) return false;
        const bool changed = s.loading || s.phase.group != origin.group ||
            std::strncmp(s.phase.name, origin.name, sizeof(origin.name));
        const bool destination = s.phase.group == command.group &&
            !std::strncmp(s.phase.name, command.name, sizeof(command.name));
        return ndb_arrive(&gate, s.timestamp, changed, command.action == Action::Travel, destination, s.gameplay);
    }
};

i32 hookSceneTick(ScenePrefix* scene) {
    static thread_local bool inside;
    auto original = engine<abi::SceneTick>(code::sceneTick);
    if (inside) return original(scene);
    inside = true;
    i32 result = original(scene);
    StateSnapshot s;
    s.timestamp = now();
    s.tid = GetCurrentThreadId();
    Mutation command;
    bool claimed = false;
    {
        std::lock_guard lock(g_stateLock);
        s.ticks = g_state.ticks + 1;
        s.fps = g_state.fps;
        if (g_state.timestamp && s.timestamp > g_state.timestamp) {
            double rate = double(g_frequency) / (s.timestamp - g_state.timestamp);
            s.fps = s.fps ? s.fps * .9 + rate * .1 : rate;
        }
        if (g_slot == Slot::Queued) {
            g_slot = Slot::Running;
            claimed = true;
            command = g_command;
        }
    }
    sampleScene(s);
    static Arrival arrival; // owned exclusively by the simulation thread
    static PlayerPin pin;
    const char* failure = nullptr;
    if (claimed && command.action == Action::Stabilize) {
        if (command.pinPlayer && arrival.gate.expires && s.timestamp <= arrival.gate.expires) {
            failure = "arrival pending";
        } else {
            const char* reason = pin.update(scene, s, &command);
            if (command.pinPlayer && !s.stabilized) failure = reason ? reason : "cannot pin player outside stable gameplay";
        }
    } else if (claimed) {
        pin = {}; // release before any warp, fast travel or direct teleport
        failure = execute(scene, s, command);
        if (!failure) {
            arrival = {};
            if (command.action != Action::Teleport && command.hasPosition) {
                arrival = {command, s.phase, {s.timestamp + 30 * g_frequency}};
            }
            StateSnapshot updated;
            sampleScene(updated);
            updated.ticks = s.ticks;
            updated.timestamp = s.timestamp;
            updated.tid = s.tid;
            updated.fps = s.fps;
            s = updated;
            arrival.gate.transitioned = s.loading;
        }
    } else if (arrival.ready(s)) {
        if (!teleport(arrival.command)) samplePlayer(s);
        arrival = {};
    } else {
        pin.update(scene, s, nullptr);
    }
    {
        std::lock_guard lock(g_stateLock);
        g_state = s;
        if (claimed) {
            g_failure = failure;
            g_result = s;
            g_slot = Slot::Done;
        }
    }
    if (claimed) g_completed.notify_one();
    inside = false;
    return result;
}

StateSnapshot submit(const Mutation& command) {
    std::unique_lock lock(g_stateLock);
    if (g_slot == Slot::Running) throw "previous command still running";
    g_command = command;
    g_slot = Slot::Queued;
    if (!g_completed.wait_for(lock, std::chrono::seconds(2), [] { return g_slot == Slot::Done; })) {
        if (g_slot == Slot::Running) throw "simulation timeout, execution already started";
        g_slot = Slot::Idle;
        throw "simulation timeout, request cancelled";
    }
    g_slot = Slot::Idle;
    if (g_failure) throw g_failure;
    return g_result;
}

Mutation mutation(const Request& req, const char* text, size_t size) {
    Mutation m;
    m.position = req.position;
    m.yaw = req.yaw;
    m.hasPosition = req.hasPosition;
    m.hasYaw = req.hasYaw;
    m.pinPlayer = req.pinPlayer;
    switch (req.command) {
        case Command::Stabilize: m.action = Action::Stabilize; break;
        case Command::Teleport: m.action = Action::Teleport; break;
        case Command::Travel:
            if (!req.transporter || req.transporter > std::size(keys)) throw "invalid transporter index";
            m.action = Action::Travel;
            m.key = keys[req.transporter - 1];
            break;
        case Command::Scene:
            if (req.name.start >= req.name.end || req.name.end > size ||
                req.name.end - req.name.start >= sizeof(m.name)) throw "invalid subphase length";
            m.group = req.group;
            std::memcpy(m.name, text + req.name.start, req.name.end - req.name.start);
            break;
        default: throw "unknown command";
    }
    return m;
}

void cameraCommand(const Request& req, Response& reply) {
    auto& cam = reply.cam;
    auto& script = reply.script;
    {
        std::lock_guard lock(g_cameraLock);
        cam = g_camera;
        script = g_script;
    }
    if (req.command == Command::CameraGet) {
        if (!cam.available) throw "no live camera commit";
        return;
    }
    double elapsed = script.locked ? double(now() - script.start_qpc) / g_frequency : 0;
    if (auto reason = ndb_change_camera(&req, &cam.pose, cam.available, elapsed, &script)) throw reason;
    script.start_qpc = now();
    {
        std::lock_guard lock(g_cameraLock);
        g_script = script;
    }
}

void telemetry(Response& reply) {
    auto& s = reply.state;
    {
        std::lock_guard lock(g_stateLock);
        s = g_state;
    }
    {
        std::lock_guard lock(g_cameraLock);
        reply.cam = g_camera;
        reply.script = g_script;
    }
    reply.pid = GetCurrentProcessId();
    if (reply.command == Command::Ping) return;
    if (at<volatile u32>(rva::sceneState) != 1 || !s.ticks) {
        i32 cachedFade = s.fadeId;
        phaseStatus(s);
        if (s.fadeId != cachedFade) s.fading = false; // no engine lookup on this thread
        s.gameplay = s.hasPlayer = s.stabilized = false;
        s.titleState = s.titleStep = -1;
        s.position = s.velocity = {};
        s.yaw = 0;
    }
}

// One command per newline-delimited connection. All input spans are consumed
// before formatting into the same buffer. Errors contain static text only.
size_t format(Message& buffer, const Response& reply, const char* reason = nullptr) {
    return ndb_reply(&reply, reinterpret_cast<const u8*>(reason),
                     reason ? std::strlen(reason) : 0, &buffer);
}

size_t dispatch(Message& buffer, size_t size) {
    // serveClient is serialized on the sole socket thread.
    static Field fields[fieldCapacity];
    Response reply{};
    try {
        Request req{};
        if (auto reason = ndb_decode(buffer.data, size, fields, fieldCapacity, &req))
            return format(buffer, reply, reason);
        reply.command = req.command;
        switch (req.command) {
            case Command::Ping: case Command::State:
                telemetry(reply);
                break;
            case Command::Scene: case Command::Travel: case Command::Teleport: case Command::Stabilize:
                reply.state = submit(mutation(req, reinterpret_cast<char*>(buffer.data), size));
                break;
            default:
                cameraCommand(req, reply);
        }
        return format(buffer, reply);
    } catch (const char* reason) {
        return format(buffer, reply, reason);
    } catch (...) {
        return format(buffer, reply, "internal companion error");
    }
}

void logMessage(const char* message, const char* detail = "") {
    char path[2048];
    DWORD size = GetEnvironmentVariableA("DEVBENCH_CTRL_LOG", path, sizeof(path));
    std::fprintf(stderr, "[devbench] %s%s\n", message, detail);
    if (size && size < sizeof(path)) {
        if (FILE* f = std::fopen(path, "a")) {
            std::fprintf(f, "[devbench] %s%s\n", message, detail);
            std::fclose(f);
        }
    }
}

bool mapped(u32 offset, size_t length, bool codePage = false) {
    MEMORY_BASIC_INFORMATION mem{};
    auto ptr = g_base + offset;
    if (!VirtualQuery(ptr, &mem, sizeof(mem)) || mem.AllocationBase != g_base ||
        mem.State != MEM_COMMIT || (mem.Protect & PAGE_GUARD)) return false;
    DWORD allowed = PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if (!codePage) allowed |= PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY;
    return (mem.Protect & allowed) &&
           ptr + length <= static_cast<u8*>(mem.BaseAddress) + mem.RegionSize;
}

const char* mismatch(u32 size) {
    auto matches = [size](const auto& site) {
        return mapped(site.rva, sizeof(site.bytes), true) && site.matches(g_base, size);
    };
#define CHECK_SITE(name) if (!matches(code::name)) return #name
    CHECK_SITE(normalTickContext);
    CHECK_SITE(normalTickCall);
    CHECK_SITE(sceneTick);
    CHECK_SITE(cameraCommitContext);
    CHECK_SITE(cameraCommitCall);
    CHECK_SITE(cameraCommit);
    CHECK_SITE(deriveAngles);
    CHECK_SITE(setFov);
    CHECK_SITE(controlledPlayer);
    CHECK_SITE(resetPose);
    CHECK_SITE(resetBody);
    CHECK_SITE(resetVelocity);
    CHECK_SITE(requestScene);
    CHECK_SITE(phaseStable);
    CHECK_SITE(fadeFinished);
    CHECK_SITE(fadeActive);
    CHECK_SITE(travel);
    CHECK_SITE(hashText);
    CHECK_SITE(internText);
    CHECK_SITE(releaseText);
    CHECK_SITE(deviceWidth);
    CHECK_SITE(deviceHeight);
    CHECK_SITE(deviceAA);
#undef CHECK_SITE
    return nullptr;
}

u32 validateImage() {
    g_base = reinterpret_cast<u8*>(GetModuleHandleA(nullptr));
    if (!g_base || !mapped(0, sizeof(IMAGE_DOS_HEADER))) return 0;
    auto& dos = at<IMAGE_DOS_HEADER>(0);
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 ||
        !mapped(dos.e_lfanew, sizeof(IMAGE_NT_HEADERS64))) return 0;
    auto& nt = at<IMAGE_NT_HEADERS64>(dos.e_lfanew);
    auto size = nt.OptionalHeader.SizeOfImage;
    if (nt.Signature != IMAGE_NT_SIGNATURE || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC || size < stockImageSize) return 0;
    if (auto site = mismatch(size)) {
        logMessage("signature mismatch at ", site);
        return 0;
    }
    for (auto offset : {rva::scene, rva::phaseState, rva::currentPhase, rva::requestedPhase,
                        rva::phasePending, rva::phaseObject, rva::playerHandle, rva::fastTravel, rva::stringPool,
                        rva::settingsWidth, rva::settingsHeight, rva::settingsAA, rva::smaa, rva::device}) {
        if (!mapped(offset, sizeof(Phase))) return 0;
    }
    return mapped(rva::camera, sizeof(CameraPrefix)) ? size : 0;
}

u8* g_stubs;
bool g_installed;
struct Patch {
    Site<5> original;
    u8 replacement[5]{0xe8};
    DWORD protection = 0;
};
Patch patches[] = {{code::normalTickCall}, {code::cameraCommitCall}};

u8* allocateNear(u32 imageSize) {
    constexpr uintptr_t step = 0x10000, limit = 0x79990000;
    auto base = reinterpret_cast<uintptr_t>(g_base);
    auto above = (base + imageSize + step - 1) & ~(step - 1);
    auto below = base - 0x10000000;
    for (uintptr_t d = 0; d <= limit; d += step) {
        for (auto address : {above + d, below - d}) {
            if (address < step || (address > base ? address - base : base - address) > limit) continue;
            auto p = VirtualAlloc(reinterpret_cast<void*>(address), 4096,
                                  MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (p) return static_cast<u8*>(p);
        }
    }
    return nullptr;
}

bool makeStub(size_t index, uintptr_t target) {
    auto stub = g_stubs + index * 16;
    stub[0] = 0x48; stub[1] = 0xb8; // mov rax, imm64
    std::memcpy(stub + 2, &target, sizeof(target));
    stub[10] = 0xff; stub[11] = 0xe0; // jmp rax
    auto& patch = patches[index];
    auto delta = reinterpret_cast<intptr_t>(stub) -
                 reinterpret_cast<intptr_t>(g_base + patch.original.rva + 5);
    if (delta < INT32_MIN || delta > INT32_MAX) return false;
    i32 rel = i32(delta);
    std::memcpy(patch.replacement + 1, &rel, sizeof(rel));
    return true;
}

// The displacements are unaligned and the patched pages must temporarily
// lose execute permission. Collect all handles before suspending any peer.
// While paused, avoid CRT allocation, logging and user-space locks.
struct Peers {
    std::vector<HANDLE> handles;
    size_t paused = 0;
    bool pause() {
        auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return false;
        THREADENTRY32 e{};
        e.dwSize = sizeof(e);
        BOOL more = Thread32First(snapshot, &e);
        bool ok = more;
        while (more) {
            if (e.th32OwnerProcessID == GetCurrentProcessId() && e.th32ThreadID != GetCurrentThreadId()) {
                auto h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_QUERY_LIMITED_INFORMATION,
                                    FALSE, e.th32ThreadID);
                if (h) {
                    // A thread ID can be recycled between the snapshot and OpenThread.
                    if (GetProcessIdOfThread(h) != GetCurrentProcessId()) {
                        CloseHandle(h);
                        ok = false;
                        break;
                    }
                    handles.push_back(h);
                } else if (GetLastError() != ERROR_INVALID_PARAMETER) { ok = false; break; }
            }
            more = Thread32Next(snapshot, &e);
        }
        ok = ok && GetLastError() == ERROR_NO_MORE_FILES;
        CloseHandle(snapshot);
        if (!ok) return false;
        for (auto h : handles) {
            if (SuspendThread(h) == DWORD(-1)) return false;
            ++paused;
        }
        return true;
    }
    void resume() { while (paused) ResumeThread(handles[--paused]); }
    ~Peers() {
        resume();
        for (auto h : handles) CloseHandle(h);
    }
};

bool changeCalls(bool install, u32 imageSize = 0) {
    Peers peers;
    if (install) {
        if (!peers.pause()) return false;
        // A mod may have changed a callee while Winsock was initializing.
        if (auto site = mismatch(imageSize)) {
            peers.resume();
            logMessage("signature mismatch at ", site);
            return false;
        }
    }
    size_t writable = 0;
    for (auto& patch : patches) {
        auto call = g_base + patch.original.rva;
        auto expected = install ? patch.original.bytes : patch.replacement;
        if (std::memcmp(call, expected, 5) ||
            !VirtualProtect(call, 5, PAGE_READWRITE, &patch.protection)) break;
        ++writable;
    }
    bool changed = writable == std::size(patches);
    if (changed) {
        for (auto& patch : patches)
            std::memcpy(g_base + patch.original.rva, install ? patch.replacement : patch.original.bytes, 5);
    }
    while (writable) {
        auto& patch = patches[--writable];
        auto call = g_base + patch.original.rva;
        DWORD ignored;
        if (!VirtualProtect(call, 5, patch.protection, &ignored))
            VirtualProtect(call, 5, PAGE_EXECUTE_READ, &ignored);
        FlushInstructionCache(GetCurrentProcess(), call, 5);
    }
    return changed;
}

bool installHooks(u32 imageSize) {
    g_stubs = allocateNear(imageSize);
    if (!g_stubs) return false;
    DWORD old;
    if (!makeStub(0, reinterpret_cast<uintptr_t>(&hookSceneTick)) ||
        !makeStub(1, reinterpret_cast<uintptr_t>(&hookCameraCommit)) ||
        !VirtualProtect(g_stubs, 4096, PAGE_EXECUTE_READ, &old) ||
        !FlushInstructionCache(GetCurrentProcess(), g_stubs, 4096) || !changeCalls(true, imageSize)) {
        VirtualFree(g_stubs, 0, MEM_RELEASE);
        g_stubs = nullptr;
        return false;
    }
    g_installed = true;
    return true;
}

void serveClient(SOCKET client) {
    DWORD timeout = 1000;
    if (setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&timeout), sizeof(timeout)) ||
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<char*>(&timeout), sizeof(timeout))) return;
    Message message{};
    auto buffer = reinterpret_cast<char*>(message.data);
    size_t used = 0, response = 0;
    auto deadline = GetTickCount64() + timeout;
    while (used < lineCapacity && GetTickCount64() < deadline) {
        int n = recv(client, buffer + used, int(lineCapacity - used), 0);
        if (n <= 0) return;
        auto end = static_cast<char*>(std::memchr(buffer + used, '\n', n));
        if (end) {
            response = dispatch(message, end - buffer);
            break;
        }
        used += n;
    }
    if (!response) response = format(message, {}, "missing newline or oversized request");
    size_t sent = 0;
    while (sent < response) {
        int n = send(client, buffer + sent, int(response - sent), 0);
        if (n <= 0) break;
        sent += n;
    }
}

void runServer(SOCKET listener, u_short port, u32 imageSize) {
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    local.sin_port = htons(port);
    BOOL reuse = TRUE;
    if (setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<char*>(&reuse), sizeof(reuse)) ||
        bind(listener, reinterpret_cast<sockaddr*>(&local), sizeof(local)) || listen(listener, 8)) {
        logMessage("cannot bind loopback IPC socket");
        return;
    }
    if (!installHooks(imageSize)) {
        logMessage("failed to install paired call hooks");
        return;
    }
    logMessage("signatures verified, hooks installed, listening on 127.0.0.1:", std::to_string(port).c_str());
    for (;;) {
        auto client = accept(listener, nullptr, nullptr);
        if (client == INVALID_SOCKET) {
            Sleep(50);
            continue;
        }
        try { serveClient(client); } catch (...) { logMessage("client handler failed"); }
        closesocket(client);
    }
}

DWORD WINAPI initialize(void*) {
    char value[16]{};
    unsigned port = 17920;
    auto length = GetEnvironmentVariableA("DEVBENCH_IPC_PORT", value, sizeof(value));
    if (length) {
        if (length >= sizeof(value)) { logMessage("invalid IPC port"); return 0; }
        auto r = std::from_chars(value, value + length, port);
        if (r.ec != std::errc{} || r.ptr != value + length || !port || port > 65535) {
            logMessage("invalid IPC port");
            return 0;
        }
    } else if (GetEnvironmentVariableA("DEVBENCH_ENABLE", value, sizeof(value)) != 1 || value[0] != '1') {
        return 0;
    }
    auto size = validateImage();
    if (!size) { logMessage("unsupported host image, hooks disabled"); return 0; }
    LARGE_INTEGER frequency;
    if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0) return 0;
    g_frequency = frequency.QuadPart;
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data)) { logMessage("WSAStartup failed"); return 0; }
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener != INVALID_SOCKET) {
        // Keep the worker and both call targets resident until process exit.
        HMODULE pinned;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                               reinterpret_cast<LPCSTR>(g_self), &pinned))
            runServer(listener, u_short(port), size);
        closesocket(listener);
    } else logMessage("IPC socket creation failed");
    WSACleanup();
    return 0;
}
} // namespace

extern "C" BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = self;
        char enabled[2]{};
        if (GetEnvironmentVariableA("DEVBENCH_IPC_PORT", nullptr, 0) ||
            (GetEnvironmentVariableA("DEVBENCH_ENABLE", enabled, sizeof(enabled)) == 1 && enabled[0] == '1')) {
            HANDLE thread = CreateThread(nullptr, 0, initialize, nullptr, 0, nullptr);
            if (thread) CloseHandle(thread);
        }
    } else if (reason == DLL_PROCESS_DETACH && g_installed && changeCalls(false)) {
        VirtualFree(g_stubs, 0, MEM_RELEASE);
    }
    return TRUE;
}
