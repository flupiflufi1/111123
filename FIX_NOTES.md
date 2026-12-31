# Исправление SF-версии (v1.2) — 31.12.2026

## v1.2 — лодку дёргало при открытии меню, затем кик

- `flight.cpp/.h`: полная остановка физики GTA — теперь обнуляются не только
  `speed`, но и `spin` + `speed_rammed`/`spin_rammed` (`zeroVehicleMotion`,
  экспорт `flight::ZeroMotion`). Раньше после playback остаточная физика
  дёргала лодку, когда матрица переставала перезаписываться.
- `cycle.cpp`: перед высадкой (`sendExitVehicle`) теперь сначала full stop,
  как в lua: обнуление скоростей + 500 мс с зажатым тормозом (кл. 14).
- Диагностика кика: текст диалога 19999 печатается в лог
  (`kick dialog text: ...`), плюс все серверные сообщения во время швартовки
  (`server message while docking: ...`). По ним будет видна причина кика —
  пришли лог после следующего запуска.
- Версия 1.2. Изменённые файлы: `src/cycle.cpp`, `src/flight.cpp`, `src/flight.h`,
  `build_gcc.bat`, `CMakeLists.txt`, `PROGRESS.md`.

---

## v1.1 — меню не открывалось, цикл падал

## Что было сломано (по твоему логу)

1. **Старт с телепортом instantly убивал цикл.** Плагин переставлял дирижабль
   в начало маршрута (`vehicle was 2516 m from the route start`), сервер
   отвечал `SetVehiclePos`, и `server moved the player` останавливал весь цикл.
2. **После прилёта меню не открывалось.** Бот жмал pad-клавишу 19
   (`emulateGTAKey`), но на Arizona меню т/с открывается **физической клавишей
   «2»** — pad-эмуляция этой клавиши до сервера не доходит. Диалогов в логе не
   было вообще, через ~7 секунд `business menu retry limit reached` — цикл
   выключался. Это и есть «долетает и выключается всё».

## Что исправлено

- `src/flight.cpp/.h` — grace-окно после собственного телепорта/старта
  маршрута (1.5 с при обычном старте, 5 с при телепорте): серверные
  `SetPlayerPos/SetVehiclePos` в это окно игнорируются
  (`cycle::OnServerOverride`).
- `src/cycle.cpp` — при открытии меню теперь отсылаются **обе** клавиши:
  pad 19 **и** физическая «2» (VK 0x32) через `PostMessageA(WM_KEYDOWN/WM_KEYUP)`
  в окно GTA — точный аналог Lua `windowKeys.tap`. Как в Lua `pressTwo`, не
  жмём, пока открыт диалог или чат. Первое нажатие — через 400 мс после
  посадки, чтобы сервер синкнул полную остановку.
- `src/game_events.cpp/.h` — `UiBlocking()`: проверка открытого SA-MP-диалога
  или поля ввода чата.
- `src/plugin.cpp` — при старте плагина лог `input API pads=.. chat=.. dialog=..`,
  видна доступность API в твоём SAMPFUNCS 5.5.
- Пока бот ждёт меню, в лог пишутся **все** входящие диалоги
  (`cycle dialog while waiting for menu id=...`) — будет видно, пришёл ли
  меню-диалог и с каким id/текстом.
- Версия поднята до **1.1** (`build_gcc.bat`, `CMakeLists.txt`).

Обновлённый проект лежит в `NexaOilBot-SF.zip` (исходники внутри заменены,
остальное без изменений). Детали — `NexaOilBot-SF/PROGRESS.md` внутри архива.

## Как обновить

Архив скачивать **не обязательно** — все изменённые файлы лежат по отдельности
в репозитории в папке `NexaOilBot-SF/` (общий вес ~120 КБ):

- `NexaOilBot-SF/src/cycle.cpp`, `flight.cpp`, `flight.h`,
  `game_events.cpp`, `game_events.h`, `plugin.cpp`
- `NexaOilBot-SF/build_gcc.bat`, `CMakeLists.txt`, `PROGRESS.md`

Скачай их и замени в своей уже распакованной папке `NexaOilBot-SF/`
(пути внутри совпадают с архивом). Дальше:

1. Запустить `build_gcc.bat` (TDM-GCC) → `build_gcc\NexaOilBot.sf`.
2. Заменить `NexaOilBot.sf` в папке игры и в папке SAMPFUNCS, перезайти в игру.

## Что посмотреть после запуска

- `input API pads=1 chat=1 dialog=1`. Если `pads=0` — pad-эмуляция в твоём
  SAMPFUNCS 5.5 отсутствует, и тогда пешая часть на WASD тоже не пойдёт
  (напиши, сделаю физические клавиши и для неё).
- После прилёта должно открыться меню. Если нет — см. лог:
  `cycle dialog while waiting for menu id=...` (все диалоги) и
  `menu key skipped: dialog or chat input is open` (если что-то было открыто).
