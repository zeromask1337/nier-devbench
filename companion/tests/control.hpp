#pragma once

// Independent ABI mirror used only by the cross-language smoke test.
// No game pointers, C++ containers or allocation ownership cross the boundary.

#include <cstddef>
#include <cstdint>

namespace ndb::control {
using std::int32_t;
using std::int64_t;
using std::uint32_t;
using std::uint8_t;
using std::size_t;
inline constexpr double pi = 3.14159265358979323846;
// Only the first 22 indices of travelHashes are transporter keys.
inline constexpr char const* keys[] = {
    "ft_BK", "ft_RC", "ft_CC", "ft_CRb", "ft_CS", "ft_DC", "ft_DI", "ft_DO",
    "ft_DD", "ft_AP", "ft_AP_C", "ft_AP_T2", "ft_AP_T", "ft_PV", "ft_FC",
    "ft_FC2", "ft_FC3", "ft_RME", "ft_RMI2", "ft_RMI", "ft_SC", "ft_AS"
};

struct Vec3 { float x, y, z; };
struct Pose {
    Vec3 eye{}, target{}, up{0, 1, 0};
    float fov = float(50 * pi / 180);
};
struct Path {
    Pose baseline;
    uint32_t mode = 0;
    double duration = 8, radius = 4, speed = 1, amplitude = .6;
};
struct Script {
    Path path;
    int64_t start_qpc = 0;
    uint32_t locked = 0, once = 0;
};
struct ArrivalGate {
    int64_t expires = 0;
    uint32_t transitioned = 0, stable = 0;
};

enum class Command : uint32_t {
    Ping, State, Scene, Travel, Teleport, Stabilize, CameraGet, CameraUnlock, CameraSet, CameraMotion
};
struct Span { uint32_t start, end; };
struct Field {
    Span key, text;
    double number;
    Vec3 point;
    uint32_t kind;
};
struct Request {
    Command command;
    int32_t group;
    Span name;
    uint32_t transporter, pinPlayer, hasPosition, hasYaw;
    Vec3 position;
    float yaw;
    uint32_t lock, hasFov;
    Path path;
    uint32_t freezeEnemies;
};
static_assert(sizeof(size_t) == 8 && sizeof(Vec3) == 12 && sizeof(Pose) == 40);
static_assert(sizeof(Path) == 80 && offsetof(Path, duration) == 48);
static_assert(sizeof(Script) == 96 && sizeof(ArrivalGate) == 16);
static_assert(sizeof(Field) == 40 && sizeof(Request) == 144 && offsetof(Request, path) == 56);

// Each field needs at least five bytes (two quotes, colon, value and
// separator). The 8192-byte socket limit includes the mandatory newline.
inline constexpr size_t lineCapacity = 8192;
inline constexpr size_t fieldCapacity = lineCapacity / 5;

struct CameraState {
    Pose pose;
    float pitch = 0, yaw = 0, roll = 0, distance = 0;
    int64_t commits = 0;
    uint32_t tid = 0;
    bool available = false;
};
struct StateSnapshot {
    int64_t ticks = 0, timestamp = 0;
    double fps = 0;
    uint32_t tid = 0;
    struct Phase { int32_t group; uint32_t hash; char name[32]; } phase{};
    uint32_t phaseState = 0, sceneState = 0, pending = 0;
    int32_t fadeId = -1;
    bool loading = true, fading = false, gameplay = false, title = false, hasPlayer = false;
    bool stabilized = false;
    int32_t titleState = -1, titleStep = -1;
    Vec3 position{}, velocity{};
    float yaw = 0;
    uint32_t width = 0, height = 0, activeWidth = 0, activeHeight = 0, aa = 0, activeAA = 0, smaa = 0;
    int64_t holdSince = 0;
    uint64_t holdBlocked = 0, holdTicks = 0;
};

struct Response {
    Command command;
    uint32_t pid;
    StateSnapshot state;
    CameraState cam;
    Script script;
};
struct Message { std::uint64_t used; uint8_t data[lineCapacity]; };
static_assert(sizeof(CameraState) == 72 && offsetof(CameraState, commits) == 56);
static_assert(sizeof(StateSnapshot) == 184 && offsetof(StateSnapshot, position) == 100);
static_assert(sizeof(Response) == 360 && offsetof(Response, script) == 264);
static_assert(sizeof(Message) == 8200);

extern "C" {
size_t ndb_reply(const Response*, const uint8_t*, size_t, Message*);
const char* ndb_decode(uint8_t*, size_t, Field*, size_t, Request*);
int32_t ndb_camera(const Path*, double seconds, Pose*);
const char* ndb_change_camera(const Request*, const Pose*, int32_t available, double elapsed, Script*);
int32_t ndb_pin(const Vec3*, const Vec3*, const Vec3*, float yaw, float current);
int32_t ndb_arrive(ArrivalGate*, int64_t, int32_t leftOrigin, int32_t travel, int32_t atTarget, int32_t playing);
}
} // namespace ndb::control
