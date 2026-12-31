#include "flight.h"

#include "plugin.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace {
using GetMiscInfoProc = stMiscInfo* (__thiscall *)(SFSAMP*);
constexpr const char* getMiscInfoExport = "?getMisc@SFSAMP@@QAEPAUMiscInfo@@XZ";
constexpr float startDistanceLimit = 50.0f;
constexpr float landingDistanceLimit = 2.5f;
constexpr DWORD landingTimeoutMs = 2500;

// GTA internal move-speed is roughly metres-per-second / 50.
constexpr float gtaSpeedScale = 50.0f;

// Pad IDs (same as Lua FLY_* / cycle.cpp)
constexpr int kSteer = 0;
constexpr int kPitch = 1;
constexpr int kLookL = 5;
constexpr int kHandbrake = 6;
constexpr int kLookR = 7;
constexpr int kBrake = 14;
constexpr int kGas = 16;

struct Playback {
    bool active = false;
    std::vector<routes::Frame> frames;
    vehicle_info* vehicle = nullptr;
    std::size_t index = 0;
    double elapsed = 0.0;
    DWORD lastTick = 0;
    DWORD landingStarted = 0;
    bool landing = false;
    // smoothed GTA speed (EMA) — убирает рывки на стыках сегментов
    float smoothSpeed[3] = { 0.0f, 0.0f, 0.0f };
    bool speedInitialized = false;
};

Playback playback;
bool completed = false;
// Сервер отвечает SetVehiclePos на наш собственный телепорт в начало
// маршрута — в это окно такие RPC не должны останавливать цикл.
DWORD overrideGraceUntil = 0;

actor_info* currentActor() {
    if (!SF || !SF->getSAMP()) {
        return nullptr;
    }

    HMODULE module = GetModuleHandleA("SAMPFUNCS.asi");
    FARPROC address = module ? GetProcAddress(module, getMiscInfoExport) : nullptr;
    if (!address) {
        return nullptr;
    }

    auto getMiscInfo = reinterpret_cast<GetMiscInfoProc>(address);
    auto* misc = getMiscInfo(SF->getSAMP());
    auto* playerPed = misc ? misc->localPlayerPed : nullptr;
    return playerPed ? playerPed->gtaPed : nullptr;
}

vehicle_info* currentVehicle() {
    actor_info* actor = currentActor();
    return actor ? actor->vehicle : nullptr;
}

bool validFrame(const routes::Frame& frame) {
    return std::isfinite(frame.x) && std::isfinite(frame.y) && std::isfinite(frame.z)
        && std::isfinite(frame.sx) && std::isfinite(frame.sy) && std::isfinite(frame.sz)
        && std::isfinite(frame.qw) && std::isfinite(frame.qx)
        && std::isfinite(frame.qy) && std::isfinite(frame.qz);
}

float mix(float a, float b, float t) {
    return a + (b - a) * t;
}

int flyAxis(int value) {
    int n = ((value + 32768) % 65536) - 32768;
    if (n < -128) {
        n = -128;
    }
    if (n > 128) {
        n = 128;
    }
    return n;
}

// Полная остановка физики GTA: линейная скорость + угловая + остатки
// столкновений. Без spin/rammed лодку дёргает, когда playback перестаёт
// перезаписывать матрицу (lua hardStopVehicle делает setCarForwardSpeed 0).
void zeroVehicleMotion(vehicle_info* vehicle) {
    vehicle->speed[0] = 0.0f;
    vehicle->speed[1] = 0.0f;
    vehicle->speed[2] = 0.0f;
    vehicle->spin[0] = 0.0f;
    vehicle->spin[1] = 0.0f;
    vehicle->spin[2] = 0.0f;
    vehicle->speed_rammed[0] = 0.0f;
    vehicle->speed_rammed[1] = 0.0f;
    vehicle->speed_rammed[2] = 0.0f;
    vehicle->spin_rammed[0] = 0.0f;
    vehicle->spin_rammed[1] = 0.0f;
    vehicle->spin_rammed[2] = 0.0f;
}

void releasePads() {
    if (!SF || !SF->getGame()) {
        return;
    }
    SF->getGame()->emulateGTAKey(kSteer, 0);
    SF->getGame()->emulateGTAKey(kPitch, 0);
    SF->getGame()->emulateGTAKey(kGas, 0);
    SF->getGame()->emulateGTAKey(kBrake, 0);
    SF->getGame()->emulateGTAKey(kHandbrake, 0);
    SF->getGame()->emulateGTAKey(kLookL, 0);
    SF->getGame()->emulateGTAKey(kLookR, 0);
}

// Only steer/pitch — NO gas/brake. Teleport + gas = speedhack kick.
void applyPads(const routes::Frame& frame) {
    if (!SF || !SF->getGame()) {
        return;
    }
    SF->getGame()->emulateGTAKey(kSteer, flyAxis(frame.lr));
    SF->getGame()->emulateGTAKey(kPitch, flyAxis(frame.ud));
    SF->getGame()->emulateGTAKey(kGas, 0);
    SF->getGame()->emulateGTAKey(kBrake, 0);
    SF->getGame()->emulateGTAKey(kHandbrake, 0);
    SF->getGame()->emulateGTAKey(kLookL, 0);
    SF->getGame()->emulateGTAKey(kLookR, 0);
}

// Build GTA matrix from quaternion.
//
// Стандарт at=front / up=up → нос вверх на дирижабле.
// Remap: at ← -up, up ← +front  (горизонтально, передом, крышей вверх).
// right без изменений — правая тройка: right × up = at.
void setMatrixFromQuat(MATRIX4X4* matrix, float qx, float qy, float qz, float qw,
    float x, float y, float z) {
    const float rightX = 1.0f - 2.0f * (qy * qy + qz * qz);
    const float rightY = 2.0f * (qx * qy - qw * qz);
    const float rightZ = 2.0f * (qx * qz + qw * qy);

    const float frontX = 2.0f * (qx * qy + qw * qz);
    const float frontY = 1.0f - 2.0f * (qx * qx + qz * qz);
    const float frontZ = 2.0f * (qy * qz - qw * qx);

    const float upX = 2.0f * (qx * qz - qw * qy);
    const float upY = 2.0f * (qy * qz + qw * qx);
    const float upZ = 1.0f - 2.0f * (qx * qx + qy * qy);

    matrix->right.X = rightX;
    matrix->right.Y = rightY;
    matrix->right.Z = rightZ;
    // было at=up, up=-front → задом + вверх дном;
    // знак на обоих осях: передом + крышей вверх
    matrix->at.X = -upX;
    matrix->at.Y = -upY;
    matrix->at.Z = -upZ;
    matrix->up.X = frontX;
    matrix->up.Y = frontY;
    matrix->up.Z = frontZ;
    matrix->pos.X = x;
    matrix->pos.Y = y;
    matrix->pos.Z = z;
}

// Smoothstep: плавнее на стыках кадров, без резкого старта/стопа сегмента.
float smoothstep(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Настоящий SLERP — без рывков ориентации на больших углах.
void slerpQuat(float ax, float ay, float az, float aw,
    float bx, float by, float bz, float bw, float t,
    float& ox, float& oy, float& oz, float& ow) {
    float dot = ax * bx + ay * by + az * bz + aw * bw;
    if (dot < 0.0f) {
        bx = -bx;
        by = -by;
        bz = -bz;
        bw = -bw;
        dot = -dot;
    }
    if (dot > 0.9995f) {
        // почти одинаковые — nlerp
        ox = mix(ax, bx, t);
        oy = mix(ay, by, t);
        oz = mix(az, bz, t);
        ow = mix(aw, bw, t);
    } else {
        const float theta = std::acos(std::clamp(dot, -1.0f, 1.0f));
        const float sinTheta = std::sin(theta);
        const float w1 = std::sin((1.0f - t) * theta) / sinTheta;
        const float w2 = std::sin(t * theta) / sinTheta;
        ox = ax * w1 + bx * w2;
        oy = ay * w1 + by * w2;
        oz = az * w1 + bz * w2;
        ow = aw * w1 + bw * w2;
    }
    const float len = std::sqrt(ox * ox + oy * oy + oz * oz + ow * ow);
    if (len > 1e-6f) {
        ox /= len;
        oy /= len;
        oz /= len;
        ow /= len;
    }
}

void applyFrame(vehicle_info* vehicle, const routes::Frame& a,
    const routes::Frame& b, float t, int durationMs, bool stop) {
    MATRIX4X4* matrix = vehicle->base.matrixStruct;

    // Плавный параметр внутри сегмента
    const float s = smoothstep(t);

    const float x = mix(a.x, b.x, s);
    const float y = mix(a.y, b.y, s);
    const float z = mix(a.z, b.z, s);

    float qx = 0.0f;
    float qy = 0.0f;
    float qz = 0.0f;
    float qw = 1.0f;
    slerpQuat(a.qx, a.qy, a.qz, a.qw, b.qx, b.qy, b.qz, b.qw, s, qx, qy, qz, qw);

    setMatrixFromQuat(matrix, qx, qy, qz, qw, x, y, z);
    vehicle->base.coords[0] = x;
    vehicle->base.coords[1] = y;
    vehicle->base.coords[2] = z;

    if (stop) {
        zeroVehicleMotion(vehicle);
        playback.smoothSpeed[0] = 0.0f;
        playback.smoothSpeed[1] = 0.0f;
        playback.smoothSpeed[2] = 0.0f;
        playback.speedInitialized = false;
        releasePads();
        return;
    }

    // Целевая скорость из сегмента (согласована с позицией → без speedhack).
    const float dt = std::max(durationMs, 1) / 1000.0f;
    // smoothstep меняет мгновенную скорость: ds/dt_param = 6t(1-t)
    // для синка с античитом берём среднюю скорость сегмента, но сглаживаем EMA.
    const float targetVx = (b.x - a.x) / dt / gtaSpeedScale;
    const float targetVy = (b.y - a.y) / dt / gtaSpeedScale;
    const float targetVz = (b.z - a.z) / dt / gtaSpeedScale;

    // EMA: чем меньше alpha — тем мягче, но больше «отставание».
    constexpr float speedAlpha = 0.18f;
    if (!playback.speedInitialized) {
        playback.smoothSpeed[0] = targetVx;
        playback.smoothSpeed[1] = targetVy;
        playback.smoothSpeed[2] = targetVz;
        playback.speedInitialized = true;
    } else {
        playback.smoothSpeed[0] += (targetVx - playback.smoothSpeed[0]) * speedAlpha;
        playback.smoothSpeed[1] += (targetVy - playback.smoothSpeed[1]) * speedAlpha;
        playback.smoothSpeed[2] += (targetVz - playback.smoothSpeed[2]) * speedAlpha;
    }

    vehicle->speed[0] = playback.smoothSpeed[0];
    vehicle->speed[1] = playback.smoothSpeed[1];
    vehicle->speed[2] = playback.smoothSpeed[2];

    applyPads(a);
}
} // namespace

bool flight::Start(const std::vector<routes::Frame>& frames, bool reverse,
    std::string& error) {
    if (frames.size() < 2) {
        error = "route has fewer than two frames";
        return false;
    }

    std::vector<routes::Frame> selected;
    if (reverse) {
        if (!routes::Reverse(frames, selected, error)) {
            return false;
        }
    } else {
        selected = frames;
    }
    for (const routes::Frame& frame : selected) {
        if (!validFrame(frame)) {
            error = "route contains non-finite position, velocity, or rotation data";
            return false;
        }
    }

    vehicle_info* vehicle = currentVehicle();
    if (!vehicle || !vehicle->base.matrixStruct) {
        error = "player must be inside a vehicle with an active matrix";
        return false;
    }
    const routes::Frame& first = selected.front();
    const float dx = vehicle->base.coords[0] - first.x;
    const float dy = vehicle->base.coords[1] - first.y;
    const float dz = vehicle->base.coords[2] - first.z;
    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    // Короткая защита и при обычном старте: сервер может прислать
    // SetVehiclePos на посадку в транспорт как раз в момент старта.
    overrideGraceUntil = GetTickCount() + 1500;
    if (distance > startDistanceLimit) {
        applyFrame(vehicle, first, first, 0.0f, 20, true);
        overrideGraceUntil = GetTickCount() + 5000;
        if (SF) {
            SF->Log("NexaOilBot SF: vehicle was %.0f m from the route start; "
                "moved it to the route start", static_cast<double>(distance));
        }
    }

    playback.active = true;
    completed = false;
    playback.frames = std::move(selected);
    playback.vehicle = vehicle;
    playback.index = 0;
    playback.elapsed = 0.0;
    playback.lastTick = GetTickCount();
    playback.landingStarted = 0;
    playback.landing = false;
    playback.smoothSpeed[0] = 0.0f;
    playback.smoothSpeed[1] = 0.0f;
    playback.smoothSpeed[2] = 0.0f;
    playback.speedInitialized = false;

    // Start at first frame with zero velocity (avoid takeoff speedhack).
    applyFrame(vehicle, playback.frames.front(), playback.frames.front(), 0.0f, 20, false);
    zeroVehicleMotion(vehicle);
    playback.smoothSpeed[0] = 0.0f;
    playback.smoothSpeed[1] = 0.0f;
    playback.smoothSpeed[2] = 0.0f;
    playback.speedInitialized = false;
    releasePads();
    return true;
}

void flight::Tick() {
    if (!playback.active) {
        return;
    }

    vehicle_info* vehicle = currentVehicle();
    if (!vehicle || vehicle != playback.vehicle || !vehicle->base.matrixStruct) {
        Stop("route playback stopped: player left or changed vehicles");
        return;
    }

    const DWORD now = GetTickCount();
    const DWORD delta = now - playback.lastTick;
    playback.lastTick = now;
    if (delta > 1500) {
        return;
    }

    const std::vector<routes::Frame>& frames = playback.frames;

    if (playback.landing) {
        const routes::Frame& last = frames.back();
        const float dx = vehicle->base.coords[0] - last.x;
        const float dy = vehicle->base.coords[1] - last.y;
        const float dz = vehicle->base.coords[2] - last.z;
        const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);

        applyFrame(vehicle, last, last, 0.0f, 20, true);

        const DWORD landedFor = now - playback.landingStarted;
        if (dist <= landingDistanceLimit || landedFor >= landingTimeoutMs) {
            completed = true;
            if (SF) {
                SF->Log("NexaOilBot SF: landing done, distance %.1f m",
                    static_cast<double>(dist));
            }
            Stop("route playback finished.");
        }
        return;
    }

    playback.elapsed += delta;
    while (playback.index + 1 < frames.size()) {
        const int frameTime = frames[playback.index + 1].timer;
        const int duration = frameTime > 0 ? frameTime : 20;
        if (playback.elapsed < duration) {
            break;
        }
        playback.elapsed -= duration;
        ++playback.index;
    }

    const routes::Frame& first = frames[playback.index];
    if (playback.index + 1 >= frames.size()) {
        applyFrame(vehicle, first, first, 0.0f, 20, true);
        playback.landingStarted = now;
        playback.landing = true;
        return;
    }

    const routes::Frame& next = frames[playback.index + 1];
    const int duration = next.timer > 0 ? next.timer : 20;
    const float fraction = std::clamp(
        static_cast<float>(playback.elapsed / static_cast<double>(duration)),
        0.0f, 1.0f);
    applyFrame(vehicle, first, next, fraction, duration, false);
}

void flight::Stop(const char* reason) {
    if (!playback.active) {
        return;
    }
    vehicle_info* vehicle = currentVehicle();
    if (vehicle && vehicle == playback.vehicle) {
        zeroVehicleMotion(vehicle);
    }
    releasePads();
    playback.active = false;
    playback.landing = false;
    playback.frames.clear();
    playback.vehicle = nullptr;
    if (reason && SF) {
        SF->Log("NexaOilBot SF: %s", reason);
    }
}

bool flight::IsActive() {
    return playback.active;
}

bool flight::TakeCompleted() {
    const bool result = completed;
    completed = false;
    return result;
}

DWORD flight::ServerOverrideGraceUntil() {
    return overrideGraceUntil;
}

void flight::ZeroMotion(vehicle_info* vehicle) {
    if (vehicle) {
        zeroVehicleMotion(vehicle);
    }
}

vehicle_info* flight::CurrentVehicle() {
    return currentVehicle();
}

actor_info* flight::CurrentActor() {
    return currentActor();
}
