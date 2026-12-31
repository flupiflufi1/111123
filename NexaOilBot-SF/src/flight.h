#pragma once

#include "plugin.h"
#include "routes.h"

#include <string>
#include <vector>

namespace flight {
bool Start(const std::vector<routes::Frame>& frames, bool reverse, std::string& error);
void Tick();
void Stop(const char* reason = nullptr);
bool IsActive();
bool TakeCompleted();
vehicle_info* CurrentVehicle();
actor_info* CurrentActor();
// До этого момента (GetTickCount) серверные SetPlayerPos/SetVehiclePos
// игнорируются: мы сами переставляли транспорт в начало маршрута.
DWORD ServerOverrideGraceUntil();
// Обнулить линейную/угловую скорость и остатки столкновений физики GTA.
void ZeroMotion(vehicle_info* vehicle);
}
