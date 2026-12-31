// Exercise the C interface emitted from Blood's Windows IR, without a game,
// display or access to the user's save data.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cassert>
#include <xinput.h>
extern "C" int ndb_test_cpu_log();
extern "C" unsigned ndb_test_peers();
static DWORD WINAPI peer_wait(void* event) {
    return WaitForSingleObject(event, 15000);
}

static void test_peer_pause() {
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    assert(stop);
    HANDLE peer = CreateThread(nullptr, 0, peer_wait, stop, 0, nullptr);
    assert(peer);
    const auto checked = ndb_test_peers();
    assert(SetEvent(stop));
    assert(WaitForSingleObject(peer, 5000) == WAIT_OBJECT_0);
    DWORD code = 0;
    assert(GetExitCodeThread(peer, &code) && code == WAIT_OBJECT_0);
    assert(CloseHandle(peer) && CloseHandle(stop));
    assert(checked == 1);
}
void test_rt_callbacks();
#endif
#include "control.hpp"
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <string>

// The portable host test links the application shards without the runtime.
// Treat traps as test failures. The Windows writer fixture and shipping DLL
// link the compiler's own trap routines.
extern "C" {
[[noreturn]] void __blood_trap_bounds(void*, uint64_t, uint64_t) { std::abort(); }
[[noreturn]] void __blood_trap_bounds_check(void*) { std::abort(); }
[[noreturn]] void __blood_trap_integer_overflow(void*) { std::abort(); }
[[noreturn]] void __blood_trap_division_by_zero(void*) { std::abort(); }
}

using namespace ndb::control;
using std::string;

static Request parse(string line, const char* expected = nullptr) {
    static Field fields[fieldCapacity];
    Request req{};
    auto error = ndb_decode(reinterpret_cast<uint8_t*>(line.data()), line.size(), fields, fieldCapacity, &req);
    if (expected) assert(error && !std::strcmp(error, expected));
    else assert(!error);
    if (!error && req.command == Command::Scene) {
        assert(req.name.start < req.name.end && req.name.end <= line.size());
        assert(line.substr(req.name.start, req.name.end - req.name.start) == "a/b");
    }
    return req;
}

static string format(const Response& r, const char* error = nullptr) {
    Message message{};
    const auto size = ndb_reply(&r, reinterpret_cast<const uint8_t*>(error),
                                error ? std::strlen(error) : 0, &message);
    assert(size == message.used && size && size <= sizeof(message.data));
    return string(reinterpret_cast<char*>(message.data), size);
}

static void replies() {
    Response r{};
    r.pid = 1403;
    r.state.ticks = 4300000000;
    r.cam.commits = 2034;
    assert(format(r) == R"({"ok":true,"pid":1403,"hooks_installed":true,"tick_count":4300000000,"camera_commits":2034})" "\n");
    assert(format(r, "bad \"key\"\\\n") == R"({"ok":false,"error":"bad \"key\"\\?"})" "\n");
    r.state.position = {1, -2.07f, .5f};
    r.state.yaw = .7f;
    r.state.stabilized = true;
    r.command = Command::Stabilize;
    assert(format(r) == R"({"ok":true,"stabilized":true,"enemy_ai_frozen":false,"player_pos":[1,-2.07,0.5],"player_rot_y":0.7})" "\n");
    r.command = Command::Teleport;
    assert(format(r) == R"({"ok":true,"player_pos":[1,-2.07,0.5],"player_rot_y":0.7})" "\n");
    r.command = Command::Travel;
    assert(format(r) == R"({"ok":true,"submitted":1})" "\n");
    r.script.locked = 1;
    r.script.path.mode = 2;
    r.command = Command::CameraMotion;
    assert(format(r) == R"({"ok":true,"locked":true,"motion":"pan_lr"})" "\n");
    r.cam.pose.fov = 0;
    r.cam.pitch = std::numeric_limits<float>::quiet_NaN();
    r.command = Command::CameraGet;
    assert(format(r) == R"({"ok":true,"eye":[0,0,0],"target":[0,0,0],"up":[0,1,0],"fov_deg":0,"fov_rad":0,"fov":0,"pitch":0,"yaw":0,"roll":0,"distance":0,"locked":true,"motion":"pan_lr"})" "\n");
    r.command = Command::State;
    r.state.fps = std::numeric_limits<double>::infinity();
    r.state.phase.group = 256;
    std::memcpy(r.state.phase.name, "ab\x01", 3);
    r.state.hasPlayer = true;
    r.state.width = 2560;
    r.state.height = 1440;
    r.state.aa = 8;
    r.state.tid = 103;
    r.cam.tid = 105;
    assert(format(r) ==
           R"({"ok":true,"pid":1403,"hooks_installed":true,"tick_count":4300000000,"camera_commits":2034,)"
           R"("frame":4300000000,"fps":0,"phase_group":256,"subphase":"ab?","phase_state":0,"scene_state":0,)"
           R"("phase_pending":0,"scene_fade_id":-1,"is_loading":true,"is_fading":false,"in_gameplay":false,)"
           R"("in_title":false,"title_state":-1,"title_step":-1,"has_player":true,"player_pos":[1,-2.07,0.5],)"
           R"("player_rot_y":0.7,"player_vel":[0,0,0],"stabilized":true,"enemy_ai_frozen":false,)"
           R"("camera_eye":[0,0,0],"camera_target":[0,0,0],"camera_up":[0,1,0],"camera_fov_deg":0,)"
           R"("camera_locked":true,"camera_motion":"pan_lr","width":2560,"height":1440,"active_width":0,)"
           R"("active_height":0,"aa_setting":8,"aa_active":0,"smaa":0,"sim_tid":103,"cam_tid":105})" "\n");
    r.state.holdSince = 4294967301;
    r.state.holdBlocked = 8589934634;
    r.state.holdTicks = 4294967320;
    const auto held = R"("enemy_ai_frozen":true,"enemy_hold_since":4294967301,"enemy_hold_blocked":8589934634,"enemy_hold_ticks":4294967320)";
    assert(format(r).find(held) != string::npos);
    r.command = Command::Stabilize;
    assert(format(r).find(held) != string::npos);
    Message msg{};
    const string longError(lineCapacity, 'a');
    assert(!ndb_reply(&r, reinterpret_cast<const uint8_t*>(longError.data()), longError.size(), &msg));
}

int main() {
#ifdef _WIN32
    // Load the exact built DLL under a distinct filename so that the Wine
    // builtin XInput module cannot satisfy this check. Keep game IPC off.
    assert(!GetEnvironmentVariableA("DEVBENCH_ENABLE", nullptr, 0));
    assert(!GetEnvironmentVariableA("DEVBENCH_IPC_PORT", nullptr, 0));
    auto proxy = LoadLibraryA(".\\devbench-test.dll");
    assert(proxy);
    auto fn = GetProcAddress(proxy, "XInputGetState");
    assert(fn && fn == GetProcAddress(proxy, MAKEINTRESOURCEA(2)));
    // Exercise lazy resolution on the test thread with an out-of-range
    // pad index. No controller is required in this disposable prefix.
    decltype(&XInputGetState) getState;
    static_assert(sizeof(getState) == sizeof(fn));
    std::memcpy(&getState, &fn, sizeof(getState));
    XINPUT_STATE state{};
    assert(getState(4, &state) != ERROR_SUCCESS);
    assert(getState(4, &state) != ERROR_SUCCESS);
    assert(FreeLibrary(proxy));
#endif
    replies();
    assert(parse(R"({"cmd":"ping"})").command == Command::Ping);
    assert(parse(R"({ "cmd" : "\u0073tate" })").command == Command::State);
    auto scene = parse(R"({"cmd":"warp","subphase":"a\/b","phase_group":256,"player_pos":[0,1.5,-2e1]})");
    assert(scene.command == Command::Scene && scene.group == 256 && scene.hasPosition);
    assert(scene.position.x == 0 && scene.position.y == 1.5f && scene.position.z == -20);
    for (size_t i = 0; i < std::size(keys); ++i) {
        auto travel = parse(R"({"cmd":"fast_travel","transporter_id":)" + std::to_string(i + 1) +
                            R"(,"transporter_key":")" + keys[i] + R"("})");
        assert(travel.command == Command::Travel && travel.transporter == i + 1);
    }
    auto tp = parse(R"({"cmd":"teleport","x":1,"y":-2,"z":3,"rot_y":-0.25})");
    assert(tp.command == Command::Teleport && tp.position.y == -2 && tp.hasYaw && tp.yaw == -.25f);
    auto pin = parse(R"({"cmd":"stabilize","enabled":true,"pos":[1,2,3]})");
    assert(pin.command == Command::Stabilize && pin.pinPlayer && pin.hasPosition && !pin.hasYaw);
    assert(!parse(R"({"cmd":"stabilize","enabled":false})").pinPlayer);
    assert(!pin.freezeEnemies);
    assert(parse(R"({"cmd":"stabilize","enabled":true,"freeze_enemies":true})").freezeEnemies);
    assert(!parse(R"({"cmd":"stabilize","enabled":true,"pin_player":false,"freeze_enemies":true})").freezeEnemies);
    assert(!parse(R"({"cmd":"stabilize","enabled":false,"freeze_enemies":true})").freezeEnemies);
    parse(R"({"cmd":"ping","c\u006dd":"ping"})", "duplicate field");
    parse(R"({"cmd":"ping","x":1,"x":1})", "duplicate field");
    parse(R"({"cmd":"ping"}!)", "trailing JSON");
    parse(R"({"cmd":"p\u0000ng"})", "expected printable ASCII");
    parse(R"({"cmd":"ping","x":1e})", "expected digits");
    parse(R"({"cmd":"ping","x":1e9999})", "invalid number");
    parse(R"({"cmd":"ping","x":[1e40,2,3]})", "number out of range");
    parse(R"({"cmd":"ping","x":[1,2]})", "invalid JSON");
    parse(R"({"cmd":"stabilize","enabled":0})", "wrong argument type");
    parse(R"({"cmd":"warp","phase_group":1.5,"subphase":"a"})", "invalid phase_group");
    parse(R"({"cmd":"warp","transporter_id":1,"transporter_key":"ft_RC"})", "conflicting transporter arguments");
    parse(R"({"cmd":"warp","transporter_id":23})", "invalid transporter index");
    parse(R"({"cmd":"teleport","x":1})", "missing argument");
    parse(R"({"cmd":"camera_motion","mode":"?"})", "unknown motion");
    parse(R"({"cmd":"camera_set","eye":[0,1,0],"target":[0,0,0],"fov":60})", "invalid camera pose or FOV");
    string longest = R"({"cmd":"ping","unused":")";
    longest.resize(lineCapacity - 3, 'a');
    longest += "\"}";
    assert(parse(longest).command == Command::Ping);
    parse(longest + " ", "missing newline or oversized request");

    Pose live{}, pose{};
    Script script{};
    auto req = parse(R"({"cmd":"camera_set","eye":[0,0,-4],"target":[0,0,0],"fov":60,"lock":false})");
    assert(!ndb_change_camera(&req, &live, false, 0, &script));
    assert(script.once && !script.locked && ndb_camera(&script.path, 0, &pose));
    assert(pose.up.y == 1 && pose.eye.z == -4 && std::abs(pose.fov - pi / 3) < 1e-6);
    auto orbit = parse(R"({"cmd":"camera_motion","mode":"orbit360","duration_s":8})");
    assert(ndb_change_camera(&orbit, &live, false, 0, &script));
    assert(!ndb_change_camera(&orbit, &pose, true, 0, &script));
    assert(script.locked && !script.once && ndb_camera(&script.path, 2, &pose));
    assert(std::abs(pose.eye.x + 4) < 1e-6 && std::abs(pose.eye.z) < 1e-6);
    auto still = parse(R"({"cmd":"camera_motion","mode":"still"})");
    assert(!ndb_change_camera(&still, &live, false, 2, &script));
    assert(ndb_camera(&script.path, 4, &pose) && std::abs(pose.eye.x + 4) < 1e-6);
    auto unlock = parse(R"({"cmd":"camera_unlock"})");
    assert(!ndb_change_camera(&unlock, &live, false, 0, &script));
    assert(!script.locked && !script.once);

    Vec3 origin{}, target{.1f, 0, 0};
    assert(ndb_pin(&target, &origin, &origin, 0, 0) == 1);
    target.x = .5f;
    assert(ndb_pin(&target, &origin, &origin, 0, 0) == 2);
    target.x = std::numeric_limits<float>::quiet_NaN();
    assert(ndb_pin(&target, &origin, &origin, 0, 0) == -1);
    ArrivalGate gate{100};
    assert(!ndb_arrive(&gate, 1, 0, 1, 0, 1));
    assert(!ndb_arrive(&gate, 2, 1, 1, 0, 1));
    assert(!ndb_arrive(&gate, 3, 0, 1, 0, 1));
    assert(ndb_arrive(&gate, 4, 0, 1, 0, 1));
    assert(!ndb_arrive(&gate, 101, 0, 1, 0, 1) && !gate.expires);
#ifdef _WIN32
    assert(SetEnvironmentVariableA("DEVBENCH_CPU_LOG", "cpu.csv"));
    test_peer_pause();
    assert(ndb_test_cpu_log() == 1);
    assert(SetEnvironmentVariableA("DEVBENCH_CPU_LOG", nullptr));
    test_rt_callbacks();
    // This small synthetic PE must fail validation before any socket or
    // in-process patch. Keep the module loaded until the test process exits.
    assert(SetEnvironmentVariableA("DEVBENCH_CTRL_LOG", "guard.log"));
    assert(SetEnvironmentVariableA("DEVBENCH_ENABLE", "1"));
    assert(LoadLibraryA(".\\devbench-test.dll"));
    for (unsigned attempt = 0; attempt < 200; ++attempt) {
        HANDLE file = CreateFileA("guard.log", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  nullptr, OPEN_EXISTING, 0, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            char log[256]{};
            DWORD n = 0;
            assert(ReadFile(file, log, sizeof(log), &n, nullptr));
            assert(CloseHandle(file));
            if (n) {
                assert(string(log, n) == "[devbench] unsupported host image, hooks disabled\n");
                return 0;
            }
        }
        Sleep(10);
    }
    assert(false && "companion did not reject the unsupported test host");
#endif
}
