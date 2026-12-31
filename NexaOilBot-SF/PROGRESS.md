# NexaOilBot-SF — статус проекта (можно продолжать)

Файл-передача контекста. Обновлён: 31.12.2026 (v1.7, выход: 1 нажатие + проверка через 4 с).

## 31.12.2026 — v1.7: ограничено 2 нажатия pad 15 с паузой 4 с

v1.6 лог: краша нет, выход работает, но бот многократно жмёт pad 15 — клавиша
переключатель «выйти/зайти», персонаж то выходил, то снова заходил, в конце
таймаут. По требованию: **одно нажатие достаточно**, через 4 секунды проверка —
если ещё в машине, ещё одно нажатие. v1.7: `exitPresses` лимит 2, пауза после
отпускания 4000 мс, общий таймаут 10 с. Дальше — ходьба к покупке бочек
(startBuyWalk/moveToward, пулы работают: diag pools=4476a950).

Замечание из лога: сервер писал «Этот транспорт зарегистрирован на жителя
Sisi_Hunter» — стоит проверить, что бот в своём дирижабле, не чужом.

## 31.12.2026 — v1.6: выход из ТС переписан по lua, без sendExitVehicle RPC

Lua AP_ExitCar выходит **не через RPC**, а клавишей enter/exit ТС:
`setCarForwardSpeed(car, 0)` → `wait(400)` → `pressEnterExit()`
(`setGameKeyState(15, 255)`, 50 мс, `setGameKeyState(15, 0)`) → ждёт высадки
до 7 с с повторами. SF-версия делала `sendExitVehicle` RPC — на нём и
сыпалось (ветка никогда не проверялась, в v1.1 приходил кик раньше).

v1.6: `requestExit` переписан фазовым автоматом `exitPhase` ровно по lua:
0 — ZeroMotion(speed) + 400 мс; 1 — pad 15 вниз (пропуск, если UiBlocking()
или PlayerFrozen(), как sampIsDialogActive/chat в lua); 2 — pad 15 вверх +
1000 мс; 3 — повтор нажатия. Таймаут 7 с как в lua. Логи каждого шага
остались для диагностики. Версия 1.6.

## 31.12.2026 — v1.5: краш на первой в истории выполняемой ветке выхода из ТС

heartbeat v1.4 показал: последний лог — состояние ExitRig («Ждёт высадки»), дальше
молчаливый краш. Важно: в v1.1 кик сервера приходил раньше, поэтому ветка
requestExit/currentVehicleId/sendExitVehicle **никогда не исполнялась** — это
непроверенный код порта (getInfo shim с хардкордным NetGame+0x3DE, пулы,
id транспорта, sendExitVehicle).

v1.5:
- `requestExit` упрощён: убран зажим тормоза (кл. 14), осталось ZeroMotion(speed)
  + 300 мс; добавлены пошаговые логи `exit: vehicle stopped id=..`,
  `exit: sendExitVehicle id=..`, `exit: player is out of the vehicle`.
- `beginCycle`: diag-лог `diag pools=%p` — проверка, что шим getInfo() возвращает
  валидные пулы в их samp.dll.
- Версия 1.5. По следующему логу будет точно видно, на каком шаге обрывается.

## 31.12.2026 — v1.4: молчаливый краш после v1.2, причина вероятно в записях spin/rammed

Краш появился ровно с v1.2 (v1.1 до него доходил до кика сервера, игры не
падала). v1.2 добавил обнуление `spin`/`speed_rammed`/`spin_rammed` в
`vehicle_info` — смещения в старом reversed-структе SFGame.h для этого GTA
могут быть неверны, запись портит память транспорта, краш проявляется при
выходе из него. v1.3 (подавление диалогов) краш не убрал.

Исправления v1.4:
- `flight.cpp`: `zeroVehicleMotion` снова обнуляет **только `speed`**
  (проверено в v1.1). Записи spin/rammed убраны полностью.
- `game_events.cpp`: колбэки `incomingRpcCallback`/`incomingPacketCallback`
  обёрнуты в try/catch — исключение не должно пересекать границу MSVC-кода
  SA-MP (иначе std::terminate → молчаливый краш без лога).
- `cycle.cpp`: heartbeat в лог каждые 5 с с текущим состоянием цикла — если
  игра зависнет, по последнему heartbeat будет видно, на каком шаге.
- Версия 1.4. Если краш повторится — нужен текст окна краша Windows.

## 31.12.2026 — v1.3: диалог 27051 показывался игроку и приходил по кругу, затем краш

Лог v1.2: выбор погрузки прошёл (`Режим погрузки водных нефтебочек включён`),
но диалог 27051 пришёл **три раза подряд**, бот каждый раз закрывал его
ответом «отмена», и игра молча крашнулась. Причина расхождения с lua:
в lua `sampev.onShowDialog` для этих диалогов делает `return false` — диалог
**вообще не показывается**, бот отвечает программно. В SF диалог показывался,
и ответы «отмена» на дубли, видимо, запускали переоткрытие меню по кругу.

Исправления:
- `game_events.cpp`: в `readDialog` добавлено подавление показа (RPC
  возвращает false, как для GPS) для бизнес-диалога 27051, покупки 978 и
  слотов 27282 **пока цикл активен** — события по-прежнему попадают в очередь
  и обрабатываются, но игрок их не видит.
- `cycle.cpp`: дубли ответов — `respond()` игнорирует повторный ответ на тот
  же dialogId в течение 1500 мс; бизнес-диалог в состоянияз высадки
  (ExitRig/ExitPier) просто игнорируется без ответа; 27051 исключён из
  блокирующего закрытия «unexpected».
- Версия 1.3.

Если краш повторится — нужен текст окна краша Windows (или crash report),
молча без него причину не вынести.

## 31.12.2026 — v1.2: лодку дёргало при открытии меню, потом кик

Лог v1.1: меню открылось (`id=27051`), бот выбрал погрузку, затем повторный
диалог 27051 и кик (`id=19999`). Дёрганье лодки — clientside остаточная физика:
playback обнулял только `speed`, а `spin`/`speed_rammed`/`spin_rammed` нет —
когда матрица перестаёт перезаписываться, физика дёргает транспорт.

Исправления:
- `flight.cpp`: `zeroVehicleMotion()` обнуляет speed + spin + rammed-скорости;
  используется в applyFrame(stop), flight::Start и flight::Stop.
  Экспорт `flight::ZeroMotion()` для cycle.
- `cycle.cpp`: перед `sendExitVehicle` теперь сначала full stop как в lua
  (hardStopVehicle + пауза 500 мс с зажатым тормозом 14), флаг `exitStopDone`.
- Диагностика кика: текст диалога 19999 печатается в лог
  (`kick dialog text: ...`), а также все серверные сообщения в состояниях
  швартовки/высадки (`server message while docking: ...`).
- Версия 1.2.

Открытый вопрос: причина кика. Если в `kick dialog text` будет античит за
телепорт/скорость — фундаментальное отличие от lua: lua летит клавишами по
вейпоинтам, а SF проигрывает маршрут матрицей (телепорт каждый кадр). Тогда
нужен либо realistic flight, либо убрать большой телепорт в начало маршрута.

## 31.12.2026 — v1.1: цикл падал после прилёта и при старте с телепортом

Лог пользователя показал два сбоя:

1. `vehicle was 2516 m from the route start` → сразу `server moved the player`
   → `cycle stopped`. Сервер отвечал SetVehiclePos на **собственный** телепорт
   в начало маршрута, и `cycle::OnServerOverride` убивал весь цикл.
   Исправление: `flight::Start` ставит grace-окно (`flight::ServerOverrideGraceUntil()`:
   1.5 с при обычном старте, 5 с при телепорте), `OnServerOverride` в это окно
   игнорирует серверные перемещения.
2. `landing done` → `business menu retry limit reached` — меню т/с не открывалось,
   диалогов в логе не было вообще. Pad-клавиша `emulateGTAKey(19)` до сервера
   не доходит: на Arizona меню открывается **физической клавишей «2»**.
   Исправление в `cycle.cpp`: `pressVehicleMenu` теперь шлёт и pad 19, и
   физическую «2» (VK 0x32) через `PostMessageA(WM_KEYDOWN/WM_KEYUP)` в окно
   GTA — точный аналог Lua `windowKeys.tap`. Плюс как в Lua `pressTwo` не жмём,
   пока открыт диалог/чат (`game_events::UiBlocking()`), и первое нажатие через
   400 мс после посадки (сервер синкнит полную остановку).

Диагностика в логе:
- при старте плагина печатается `input API pads=.. chat=.. dialog=..` — если
  `pads=0`, pad-эмуляция в их SAMPFUNCS 5.5 отсутствует (тогда и пешая часть
  на WASD не пойдёт, нужен отдельный патч);
- пока состояние ожидания меню, логируются **все** входящие диалоги
  (`cycle dialog while waiting for menu id=..`) — видно, пришёл ли меню-диалог
  и с каким id/текстом.

Версия поднята до 1.1 (`build_gcc.bat`, `CMakeLists.txt`). Пересобрать
`build_gcc.bat`, заменить `NexaOilBot.sf` в игре.

## Цель

Переписать `NexaOilBot.lua` (MoonLoader Lua, ~8700 строк) на SAMPFUNCS-плагин C++
(`.sf`, DLL). Порт уже существовал (`src/*.cpp`), основная логика доделана,
оставалось: добрать заглушки и **собрать**.

## СТАТУС: СОБРАНО ✅

`build_gcc.bat` отрабатывает полностью, ошибок компиляции и линковки нет.
Выход: `build_gcc\NexaOilBot.sf` (~3.7 МБ).

Ресурсы скопированы рядом с `.sf` и в игру:
- `build_gcc\NexaOilBot\{img,chest,config,routes}` (routes: 6 × `.nxr`,
  242–245, 247, 248 — из `build\out\Release\NexaOilBot\routes\`);
- продублировано в `C:\Games\arizonarp\NexaOilBot.sf` + `C:\Games\arizonarp\NexaOilBot\`
  для проверки в игре.

Осталось: проверить в игре; опционально — остаточные заглушки.

**30.12.2026 — первый запуск в игре:** плагин загрузился, шимы/GPS/диалоги
отработали, но меню крашнулось на `IM_ASSERT` ImGui (`ImDrawCornerFlags_All=15`
→ `ImDrawFlags_RoundCornersAll`). Исправлено в `src/menu.cpp:574`,
пересобрано и задеплоено. Подробности: `CRASH_FIX.md`.

**30.12.2026 — «cycle vehicle is too far from the route start», старт не шёл:**
все 6 маршрутов `.nxr` начинаются **у пирса** (`-2077.86, 1419.22, 23.70` —
это же `pierX/pierY/pierZ` в `cycle.cpp`), а `flight::Start` жёстко требовал,
чтобы дирижабль стоял в 50 м от первой кадровой точки (`startDistanceLimit`).
Если дирижабль не у пирса (спавн, остался у вышки) — каждый нажатие «Старт»
валилось в `stop(error)`. В оригинале `oil.lua` такого ограничения нет:
`FLY.play()` делает `flyPlace(car, first.x, first.y, first.z)` — переставляет
транспорт в первую точку маршрута.
Исправлено в `src/flight.cpp`: при отдалении > 50 м от старта дирижабль
переставляется в первый кадр (`applyFrame` + обнуление скорости) с логом
`vehicle was N m from the route start; moved it to the route start`.
Собрано `build_gcc.bat`, задеплоено в `C:\Games\arizonarp\NexaOilBot.sf` и
`C:\Games\arizonarp\SAMPFUNCS\NexaOilBot.sf`.

## Что уже сделано (код)

- **Хоткей** — `menu_pages.h/.cpp`: `hotkeyCode`, `hotkeyCapture/Armed`,
  `pollHotkeyCapture()` (GetAsyncKeyState, Esc-отмена), `gameContextAllowsHotkey()`,
  экспорт `menu_pages::PollHotkey()` → `cycle::Toggle()`, кнопка бинда в настройках.
- **CEF-пакет 220** — `game_events.cpp`: `incomingPacketCallback` (формат readCef),
  хук `RAKHOOK_TYPE_INCOMING_PACKET`; `menu_pages::HandleCefEvent()` —
  `event.player.addMoney/addAZ` → статистика (с пропуском при активном цикле,
  дедуп AZ через `recordAzGained`).
- **HUD** — `menu.cpp`: `drawHud()` (окно `##nexahud`), `menu::Draw()`
  (снег/Escape при закрытом меню, mouse_input только при открытом);
  `menu_pages::Hud()` возвращает `HudSnapshot`; `cycle::StageName/CurrentRig/SessionSeconds`.
- **Ларцы из серверных сообщений** — `menu_pages.cpp`: `parseChestAmount`,
  `findChestIdByName`, `saveCaseObjects`, `addCaseCount`, `chestAddOnce`,
  `handleChestMessage()` (вызов из `onServerMessage`).
- **Копирование конфига** — `copyConfigurationToClipboard()`.
- **Кнопка PNG** — проверка `NexaOilBot\chest\<id>.png`, лог отсутствующих.
- **plugin.cpp mainloop** — `menu_pages::PollHotkey()` после `cycle::Tick()`.

Не портировано намеренно (по договорённости): glass/blur настройки, звуки UI,
скачивание PNG-картинок ларцов, HUD-перемещение double-LMB drag.

## Сборка: окружение

- **cmake/msbuild/cl.exe в системе НЕТ** (проверено поиском). Прежняя
  MSVC-сборка (`build/*.vcxproj`, `build/NexaOilBot.dir/Release/*.obj`)
  невоспроизводима.
- **Единственный компилятор: `C:\TDM-GCC-64\bin\g++.exe`** (tdm64-1, gcc 10.3.0,
  mingw-w64). Проверено: `-m32` компилирует и линкует, `#pragma warning` в SDK
  безвредны.
- **SDK**: `C:\Games\popa\vpn\NexaOilBot\NexaOilBot\SAMPFUNCS-SDK-5.7.1 (1)\cmake-sf-plugin\lib\SFAPI\`.
- **Работающий SAMPFUNCS**: `C:\Games\arizonarp\SAMPFUNCS.asi` — реальный хост,
  его таблица экспортов сохранена в `C:\Temp\opencode\asi_exports.txt` (346 имён).

## Файлы сборки

- **`build_gcc.bat`** — скрипт сборки (в `NexaOilBot-SF`):
  `g++.exe -m32 -std=c++17 -O1 -w -DSAMPFUNCS_SAMPVER_037R3_1 -DSAMPFUNCS_API=`
  `-DNEXAOILBOT_VERSION=\"1.0\" -I third_party/imgui -I backends`,
  компилирует 18 TU (11 `src/*.cpp` + **`src/sf_shim.cpp`** + imgui + backends),
  линкует `-shared` с `SAMPFUNCS.lib`, `-static-libgcc -static-libstdc++`,
  libs: `bcrypt comctl32 d3d9 dwmapi user32 windowscodecs ole32 uuid gdi32 shell32 advapi32`.
  Выход: `build_gcc\NexaOilBot.sf`. Объекты кэшируются в `build_gcc\*.o`
  (перекомпилировать всё подряд — удалить `build_gcc\*.o`).
- **`src/sf_shim.cpp`** (новый) — см. ниже; в `CMakeLists.txt` НЕ добавлять
  (нужен только под MinGW, там `#ifdef __GNUC__`).

## Стратегия линковки: шим-слой (РЕАЛИЗОВАНО)

`SAMPFUNCS.lib` содержит MSVC-имена (`__imp_?getSAMP@SAMPFUNCS@@...`),
GCC ожидает `__imp___ZN9SAMPFUNCS7getSAMPEv`. IAT/asm-трюки отвергнуты
(gas не принимает `?` в метках). Решение:

1. **Весь проект компилируется с `-DSAMPFUNCS_API=`** (макрос в `SFCommon.h`
   под `#ifndef` — безопасно перебивается). Все обращения к SF API становятся
   прямыми вызовами `__ZN...`.
2. **`src/sf_shim.cpp`** определяет ровно 31 функцию — mangling совпадает
   автоматически (имена берутся из заголовков SDK). Каждый шим находит
   реальную функцию через **`GetProcAddress`** по имени из таблицы экспортов
   `.asi` (`asi_exports.txt`, НЕ из import lib — там расхождения:
   `PickupPool` vs `stPickupPool`, `DialogInfo` vs `stDialogInfo`) и вызывает
   её через указатель нужного соглашения. Резолвер: `GetModuleHandleA("SAMPFUNCS.asi")`
   с фолбэком на Toolhelp-перечисление модулей; `isReadable` = `VirtualQuery`.
3. Итог линковки: 0 `undefined reference` (список был в `C:\Temp\opencode\linklog.txt`).

## Ключевые проверенные факты (не перепроверять)

- **`Log`** — cdecl-вариадик: this=[ebp+8], fmt=[ebp+0xc] (disasm).
  Шим: `vsnprintf` в буфер 16384 → экранирование `%`→`%%` (реальный Log
  прогонит через printf второй раз) → вызов `Log(this, escaped)` cdecl-указателем.
- **`registerChatCommand(std::string, CommandProc)`** — thiscall, MSVC-строка
  24 байта **инлайном** на стеке (SSO: `cmp [x+0x14],0x10; jb`), callee-pop 28
  (`ret $1c`), callee деструктит строку. GCC передаёт `std::string` указателем
  (Itanium ABI) → шим конвертирует в `MsvcString` (union16 + size@16 + capacity@20,
  SSO capacity=15) и **команды держим ≤15 символов** (oilh/oillic/oiltab/oilroute),
  чтобы не было кросс-heap `free`. Колбэк DLL вызывает отдельным адресом →
  8 stdcall-трамплинов `chatCommandTrampoline0..7` + слоты `g_chatCallbacks[8]`.
  Трамплин передаётся в DLL через `reinterpret_cast<CommandProc>`.
- **`getInfo@SFSAMP` в .asi ОТСУТСТВУЕТ** (в import lib есть — не верить ему).
  `getSAMPAddr()` возвращает **base samp.dll**, а не stSAMP* (disasm:
  `GetModuleHandleA("samp.dll")` → `mov [0x10147168],eax` → лог
  "samp.dll base addres: 0x%p"). **Реализация шима**: `getNetGame()`
  (`[0x1014716C]`, инициализация: `cmp [netGame+0x3DE],0x63de` — валидация)
  → `pools = *(stSAMPPools**)(netGame + 0x3DE)` (валидация ровно 0x24 байт =
  sizeof(stSAMPPools); `playerPool = [pools+8]`, `vehiclePool +0xc`,
  `pickupPool +0x10`), возврат — статический `stSAMP stub` с полем `pools`
  (цикл-код использует только `info->pools`).
- **SFSAMP-singleton = `0x10147160`** (не this у всех методов — реальные
  методы сами делают `mov ecx, 0x10147160`, наш this игнорируется).
- GCC ABI проверен тестами (`C:\Temp\opencode\cc\abi.s`): `__thiscall`-указатель —
  this в `%ecx`, callee-pop ✓; 24-байтный POD через thiscall-указатель инлайном
  (callee pop 28) ✓; std::string по значению указателем, callee pop 8 ✓.
- Структуры SDK на STL-пересечения проверены: stSAMP/stSAMPPools/stInputInfo/
  stDialogInfo/stMiscInfo — POD ✓; `SampString` в коде не используется ✓.
- `SFSAMP::getMisc/getInput/getDialog/getPlayers/...` возвращают указатели на
  глобалы DLL (`[0x10147178..]`) — чтение полей нашим кодом безопасно (POD).
- dwmapi-символы (`DwmEnableBlurBehindWindow` и др.) — просто `-ldwmapi` в линковке.

### Список 31 шима (все определены в sf_shim.cpp)

```
SAMPFUNCS:  initPlugin, Log, getSAMP, getGame, getRender, getRakNet
SFRender:   BeginRender, EndRender, getD3DDevice, registerD3DCallback
SFSAMP:     IsInitialized, getInfo (нет в .asi — getNetGame+0x3DE),
            getMisc, getInput, getDialog,
            sendExitVehicle, sendEnterVehicle, sendDialogResponse,
            sendPickedUpPickup, registerChatCommand
SFGame:     emulateGTAKey, isGTAForeground, registerWndProcCallback
SFRakNet:   DecodeString, registerRakNetCallback
BitStream:  ctor(unsigned char*, unsigned int, bool), dtor,
            IgnoreBits, Read(char*, int), ReadBits(unsigned char*, int, bool)
stPickupPool: IsPickupExists  (в .asi имя класса PickupPool)
```

## Правки исходников для GCC (сделаны)

1. `src/menu.cpp`:
   - `<wrl/client.h>` и `Microsoft::WRL::ComPtr` заменены на свой мини-ComPtr
     (шаблон в анонимном namespace: `ptr/Get/GetAddressOf/Detach`).
   - `IID_PPV_ARGS(factory.GetAddressOf())` → явный `IID_IWICImagingFactory`
     + `reinterpret_cast<void**>` (без `__uuidof`).
   - Добавлен `#ifndef WM_MOUSEHWHEEL / #define 0x020E`.
2. `src/plugin.cpp`:
   - `registerD3DCallback(D3DMETHOD_PRESENT, &presentCallback)` →
     `reinterpret_cast<void*>(&presentCallback)` (и RESET) — GCC не допускает
     неявного преобразования функции в `void*`.
   - Добавлена `std::string NarrowPath(const std::wstring&)` (WideCharToMultiByte CP_ACP)
     — объявлена в `src/plugin.h`.
3. **fstream не принимает wstring под MinGW** (`make_preferred` ошибка):
   - `menu_pages.cpp`: 4× `ifstream(NarrowPath(path))`, 3× `ofstream(NarrowPath(temporaryPath))`.
   - `routes.cpp`: своя локальная `narrowPath()` (файл не должен зависеть от
     `plugin.h` — он используется в `NexaOilRoutePacker`), `#include <windows.h>`.

## Порядок продолжения

1. **Проверить в игре**: `C:\Games\arizonarp\NexaOilBot.sf` + `NexaOilBot\`
   уже скопированы; SAMPFUNCS.asi на месте. Смотреть лог SAMPFUNCS
   (шлют `SAMPFUNCS: ...`) и свои `SF->Log`.
2. Если краш при регистрации команды/вызове Log — см. факты выше
   (соглашения уже проверены, но MSVC-строка — самое хрупкое место).
3. Остаточные заглушки (по желанию): glass/blur, звуки UI.

## Прочее

- Git в проекте отсутствует; изменения не закоммичены.
- `CMakeLists.txt` не менялся (эталон исходников/флагов; при возврате к MSVC
  `sf_shim.cpp` НЕ добавлять — он под `#ifdef __GNUC__` и всё равно отключится).
- Тестовые файлы компиляции: `C:\Temp\opencode\cc\`, лог линковки:
  `C:\Temp\opencode\linklog.txt`, лог сборки: `C:\Temp\opencode\build1.log`.
- Ранее предполагавшийся вариант шимов через IAT-слоты/asm-метки отвергнут:
  gas не принимает `?` в метках; `SAMPFUNCS.lib` тянуть не удалось
  (`_imp_?имя` vs `_imp___ZN...`).
