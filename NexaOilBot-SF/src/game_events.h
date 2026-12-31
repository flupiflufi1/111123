#pragma once

namespace game_events {
bool Initialize();
void RequestGps();
void ProcessPending();
bool PlayerFrozen();
// true, если открыт SA-MP-диалог или поле ввода чата (нельзя слать клавиши). 
bool UiBlocking();
}
