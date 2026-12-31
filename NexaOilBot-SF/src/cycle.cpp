#include "cycle.h"

#include "flight.h"
#include "game_events.h"
#include "menu_pages.h"
#include "plugin.h"
#include "routes.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <initializer_list>
#include <string>
#include <vector>

namespace {
enum class State {
    Idle,
    WaitVehicle,
    ToRig,
    WaitRigMenu,
    WaitRigSellMenu,
    ExitRig,
    WalkBuy,
    WaitBuy,
    WalkLoad,
    WaitLoad,
    EnterForReturn,
    ToPier,
    WaitPierMenu,
    ExitPier,
    WalkUnload,
    WaitUnload,
    WalkSell,
    WaitSell,
    EnterForNext,
    EnterForRigMenu
};

struct RigLocation {
    int id;
    float x;
    float y;
    float z;
    float buyX;
    float buyY;
    float buyZ;
};

struct Pickup {
    int id = -1;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

constexpr std::array<RigLocation, 6> rigLocations = {{
    {242, 824.0286f, 559.9875f, 15.7269f, 830.8013f, 564.1176f, 14.0178f},
    {243, -714.8657f, 1867.1082f, 15.9306f, -717.8364f, 1873.9644f, 14.1334f},
    {244, -3183.5479f, -370.8011f, 16.9163f, -3190.2742f, -366.9694f, 14.9888f},
    {245, 345.2241f, 360.6177f, 16.2000f, 351.5299f, 365.3330f, 14.4752f},
    {247, 197.7544f, 3293.9607f, 16.7148f, 190.7579f, 3291.4822f, 14.5910f},
    {248, -1070.2727f, -3184.9438f, 16.2602f, -1066.8680f, -3191.7629f, 14.5520f}
}};
constexpr float pierX = -2077.8589f;
constexpr float pierY = 1419.2172f;
constexpr float pierZ = 23.7032f;
constexpr float saleX = -2069.1274f;
constexpr float saleY = 1421.9183f;
constexpr float saleZ = 22.4281f;
constexpr DWORD stepTimeout = 30000;

std::atomic<bool> activeFlag{ false };
std::atomic<bool> toggleRequested{ false };
State state = State::Idle;
DWORD stateStarted = 0;
DWORD sessionStartedAt = 0;
DWORD nextAction = 0;
DWORD keyReleaseAt = 0;
bool menuKeyDown = false;
// Фаза выхода из ТС ровно как в lua AP_ExitCar: 0 — гасим скорость,
// 1 — жмём pad 15 (enter/exit), 2 — отпускаем, 3 — ждём и повторяем.
int exitPhase = 0;
int exitPresses = 0;
// Дубли одного и того же диалога не отвечаем повторно — иначе сервер
// переоткрывает меню по кругу.
int lastRespondDialog = -1;
DWORD lastRespondAt = 0;
DWORD lastHeartbeat = 0;
bool altKeyDown = false;
int menuRetries = 0;
int currentRig = 0;
int actionPickupId = -1;
bool carrying = false;
vehicle_info* ownVehicle = nullptr;
std::vector<routes::Frame> currentRoute;
Pickup target;
// Поиск пикапа с повторами (как в Lua: 3 сек до начала движения).
bool pickupSearchActive = false;
DWORD pickupSearchUntil = 0;
// Пикап пропал во время погрузки — отсчёт до восстановления (Lua markerStable).
DWORD pickupMissingSince = 0;
// Сколько раз восстанавливали погрузку (Lua loadRecoveries, лимит 2).
int pickupRecoveries = 0;
// Параметры текущего поиска пикапа (Lua CYCLE_AfterBuy/AfterMenuPier).
State searchState = State::WalkLoad;
float searchRadius = 12.0f;
int searchModelA = 19300;
int searchModelB = 0;
// Ответ в меню слотов уже отправлен — пикап больше не проверяем.
bool slotDialogResponded = false;
// Действие, выбранное в бизнес-меню: 'l' — погрузка, 'u' — выгрузка, 's' — продажа.
char cycleAction = 0;

bool contains(const std::string& text, const char* part) {
    return text.find(part) != std::string::npos;
}

void log(const char* message) {
    if (SF) {
        SF->Log("NexaOilBot SF: cycle %s", message);
    }
}

// Физическая клавиша «2» (VK 0x32). Pad-эмуляция (emulateGTAKey 19) одной
// этой клавиши до сервера не доходит — меню т/с на Arizona открывается
// именно физическим нажатием «2». Дублируем Lua windowKeys.tap: PostMessage
// WM_KEYDOWN/WM_KEYUP непосредственно в окно GTA.
constexpr WORD menuVirtualKey = 0x32;

HWND gameWindow() {
    HWND hwnd = nullptr;
    while ((hwnd = FindWindowExA(nullptr, hwnd, "Grand theft auto San Andreas", nullptr)) != nullptr) {
        DWORD pid = 0;
        if (GetWindowThreadProcessId(hwnd, &pid) && pid == GetCurrentProcessId()) {
            return hwnd;
        }
    }
    return nullptr;
}

void postGameKey(WORD vk, bool down) {
    const HWND hwnd = gameWindow();
    if (!hwnd) {
        return;
    }
    const UINT scan = MapVirtualKeyA(vk, 0);
    LONG lParam = static_cast<LONG>(1 + (scan << 16));
    if (!down) {
        lParam |= static_cast<LONG>(0xC0000000u);
    }
    PostMessageA(hwnd, down ? WM_KEYDOWN : WM_KEYUP, vk, lParam);
}

void releaseMenuKey() {
    if (!menuKeyDown) {
        return;
    }
    if (SF && SF->getGame()) {
        SF->getGame()->emulateGTAKey(19, 0);
    }
    postGameKey(menuVirtualKey, false);
    menuKeyDown = false;
}

void releaseKeys() {
    if (SF && SF->getGame()) {
        SF->getGame()->emulateGTAKey(0, 0);
        SF->getGame()->emulateGTAKey(1, 0);
        SF->getGame()->emulateGTAKey(16, 0);
        SF->getGame()->emulateGTAKey(21, 0);
        SF->getGame()->emulateGTAKey(14, 0);
    }
    releaseMenuKey();
    if (altKeyDown) {
        keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
        altKeyDown = false;
    }
    keyReleaseAt = 0;
}

void stop(const char* reason) {
    flight::Stop();
    releaseKeys();
    activeFlag.store(false);
    state = State::Idle;
    stateStarted = 0;
    sessionStartedAt = 0;
    nextAction = 0;
    currentRig = 0;
    ownVehicle = nullptr;
    currentRoute.clear();
    actionPickupId = -1;
    carrying = false;
    menuRetries = 0;
    pickupSearchActive = false;
    pickupSearchUntil = 0;
    pickupMissingSince = 0;
    pickupRecoveries = 0;
    slotDialogResponded = false;
    cycleAction = 0;
    exitPhase = 0;
    exitPresses = 0;
    lastRespondDialog = -1;
    if (reason) {
        log(reason);
    }
}

bool currentVehicleId(int& id) {
    if (!SF || !SF->getSAMP() || !ownVehicle) {
        return false;
    }
    stSAMP* info = SF->getSAMP()->getInfo();
    stVehiclePool* pool = info && info->pools ? info->pools->vehiclePool : nullptr;
    if (!pool) {
        return false;
    }
    for (int index = 0; index < SAMP_MAX_VEHICLES; ++index) {
        if (pool->gtaVehicle[index] == ownVehicle && pool->isListed[index]) {
            id = index;
            return true;
        }
    }
    return false;
}

bool isInOwnVehicle() {
    return ownVehicle && flight::CurrentVehicle() == ownVehicle;
}

const RigLocation* locationFor(int id) {
    for (const RigLocation& location : rigLocations) {
        if (location.id == id) {
            return &location;
        }
    }
    return nullptr;
}

bool chooseRoute(bool skipCurrent, int& rigId,
    std::vector<routes::Frame>& frames, std::string& error) {
    const auto rigData = menu_pages::Rigs();
    vehicle_info* vehicle = flight::CurrentVehicle();
    if (!vehicle) {
        error = "sit in the airship before starting";
        return false;
    }

    double bestScore = -1e30;
    int bestId = 0;
    std::vector<routes::Frame> bestFrames;
    for (const RigLocation& location : rigLocations) {
        if (skipCurrent && location.id == currentRig) {
            continue;
        }
        std::vector<routes::Frame> candidate;
        std::string loadError;
        if (!routes::Load(location.id, candidate, loadError)) {
            continue;
        }
        const routes::Frame& end = candidate.back();
        const double dx = vehicle->base.coords[0] - end.x;
        const double dy = vehicle->base.coords[1] - end.y;
        const double distance = std::sqrt(dx * dx + dy * dy);
        double oil = -1.0;
        for (const menu_pages::RigInfo& rig : rigData) {
            if (rig.id == location.id && rig.known) {
                oil = rig.liters;
                break;
            }
        }

        double score = -distance;
        if (oil >= 500.0) {
            score = oil * 1000.0 - distance;
        } else if (oil >= 0.0 || skipCurrent) {
            score -= 10000000.0;
        }
        if (score > bestScore) {
            bestScore = score;
            bestId = location.id;
            bestFrames.swap(candidate);
        }
    }
    if (bestId == 0) {
        error = "no packaged water-rig route is available";
        return false;
    }
    rigId = bestId;
    frames.swap(bestFrames);
    return true;
}

bool chooseNearestRoute(int& rigId, std::vector<routes::Frame>& frames,
    float& distance, std::string& error) {
    vehicle_info* vehicle = flight::CurrentVehicle();
    if (!vehicle) {
        error = "sit in the airship before starting";
        return false;
    }

    double bestDistance = 1e30;
    int bestId = 0;
    std::vector<routes::Frame> bestFrames;
    for (const RigLocation& location : rigLocations) {
        std::vector<routes::Frame> candidate;
        std::string loadError;
        if (!routes::Load(location.id, candidate, loadError)) {
            continue;
        }
        const routes::Frame& end = candidate.back();
        const double dx = vehicle->base.coords[0] - end.x;
        const double dy = vehicle->base.coords[1] - end.y;
        const double candidateDistance = std::sqrt(dx * dx + dy * dy);
        if (candidateDistance < bestDistance) {
            bestDistance = candidateDistance;
            bestId = location.id;
            bestFrames.swap(candidate);
        }
    }
    if (bestId == 0) {
        error = "no packaged water-rig route is available";
        return false;
    }
    rigId = bestId;
    distance = static_cast<float>(bestDistance);
    frames.swap(bestFrames);
    return true;
}

bool findPickup(int model, float x, float y, float z, float maxDistance, Pickup& result) {
    if (!SF || !SF->getSAMP()) {
        return false;
    }
    stSAMP* info = SF->getSAMP()->getInfo();
    stPickupPool* pool = info && info->pools ? info->pools->pickupPool : nullptr;
    if (!pool) {
        return false;
    }

    const float maxDistanceSquared = maxDistance * maxDistance;
    float bestDistanceSquared = maxDistanceSquared;
    bool found = false;
    for (int index = 0; index < SAMP_MAX_PICKUPS; ++index) {
        if (!pool->IsPickupExists(index) || pool->pickup[index].modelId != model) {
            continue;
        }
        const float dx = pool->pickup[index].position[0] - x;
        const float dy = pool->pickup[index].position[1] - y;
        const float dz = pool->pickup[index].position[2] - z;
        const float distanceSquared = dx * dx + dy * dy + dz * dz;
        if (distanceSquared < bestDistanceSquared) {
            bestDistanceSquared = distanceSquared;
            result = { index, pool->pickup[index].position[0],
                pool->pickup[index].position[1], pool->pickup[index].position[2] };
            found = true;
        }
    }
    return found;
}

void startWalk(State nextState, const Pickup& pickup) {
    target = pickup;
    actionPickupId = -1;
    slotDialogResponded = false;
    pickupMissingSince = 0;
    state = nextState;
    stateStarted = GetTickCount();
    nextAction = 0;
    switch (nextState) {
    case State::WalkBuy: log("walking to the barrel purchase point"); break;
    case State::WalkLoad: log("walking to the loading point"); break;
    case State::WalkUnload: log("walking to the unloading point"); break;
    case State::WalkSell: log("walking to the sale point"); break;
    default: break;
    }
}

void pressAction() {
    if (altKeyDown || !SF || !SF->getGame()) {
        return;
    }
    keybd_event(VK_MENU, 0, 0, 0);
    altKeyDown = true;
    keyReleaseAt = GetTickCount() + 140;
}

void pressVehicleMenu() {
    if (menuKeyDown) {
        return;
    }
    if (game_events::UiBlocking()) {
        // Как в Lua pressTwo: не жмём, пока открыт диалог или чат.
        log("menu key skipped: dialog or chat input is open");
        return;
    }
    if (SF && SF->getGame()) {
        // TOGGLESUBMISSION (pad «2») — открытие меню бизнеса в машине.
        SF->getGame()->emulateGTAKey(19, 255);
    }
    postGameKey(menuVirtualKey, true);
    menuKeyDown = true;
    keyReleaseAt = GetTickCount() + 150;
}

void startMenuWait(State menuState) {
    state = menuState;
    stateStarted = GetTickCount();
    nextAction = 0;
    menuRetries = 0;
}

void startFlight(bool reverse) {
    std::string error;
    if (!flight::Start(currentRoute, reverse, error)) {
        stop(error.c_str());
        return;
    }
    state = reverse ? State::ToPier : State::ToRig;
    stateStarted = GetTickCount();
    nextAction = 0;
    log(reverse ? "flying to the pier" : "flying to the water rig");
}

void startBuyWalk() {
    const RigLocation* location = locationFor(currentRig);
    if (!location) {
        stop("current rig has no purchase coordinates");
        return;
    }
    Pickup pickup = { -1, location->buyX, location->buyY, location->buyZ };
    Pickup live;
    if (findPickup(3632, location->buyX, location->buyY, location->buyZ, 12.0f, live)) {
        pickup = live;
    }
    startWalk(State::WalkBuy, pickup);
}

bool pickupExists(int id) {
    if (id < 0 || !SF || !SF->getSAMP()) {
        return false;
    }
    stSAMP* info = SF->getSAMP()->getInfo();
    stPickupPool* pool = info && info->pools ? info->pools->pickupPool : nullptr;
    return pool && pool->IsPickupExists(id);
}

// Пикап у своего транспорта: 19300 (погрузка/выгрузка), при необходимости 1559.
bool findVehiclePickup(float maxDistance, int firstModel, int secondModel, Pickup& result) {
    if (!ownVehicle) {
        return false;
    }
    const float x = ownVehicle->base.coords[0];
    const float y = ownVehicle->base.coords[1];
    const float z = ownVehicle->base.coords[2];
    return findPickup(firstModel, x, y, z, maxDistance, result)
        || (secondModel != 0 && findPickup(secondModel, x, y, z, maxDistance, result));
}

// Lua: пикап ищется до 3 секунд, до начала движения.
void beginPickupSearch(State nextState, float radius, int firstModel, int secondModel) {
    searchState = nextState;
    searchRadius = radius;
    searchModelA = firstModel;
    searchModelB = secondModel;
    pickupSearchActive = true;
    pickupSearchUntil = GetTickCount() + 3000;
    pickupMissingSince = 0;
    log("searching for the barrel pickup (up to 3 s)");
}

// Lua CYCLE.reopenLoadMenu: не больше 2 восстановлений, затем посадка и повторное
// открытие бизнес-меню вышки.
void recoverLoadPickup() {
    if (++pickupRecoveries > 2) {
        stop("the loading marker disappeared (recovery limit reached)");
        return;
    }
    log("loading marker disappeared; reopening the rig menu");
    slotDialogResponded = false;
    if (isInOwnVehicle()) {
        startMenuWait(State::WaitRigMenu);
    } else {
        state = State::EnterForRigMenu;
        stateStarted = GetTickCount();
        nextAction = 0;
    }
}

void startLoadWalk() {
    if (!ownVehicle) {
        stop("own airship is unavailable for loading");
        return;
    }
    Pickup pickup;
    if (findVehiclePickup(12.0f, 19300, 1559, pickup)) {
        startWalk(State::WalkLoad, pickup);
        return;
    }
    beginPickupSearch(State::WalkLoad, 12.0f, 19300, 1559);
}

void startUnloadWalk() {
    if (!ownVehicle) {
        stop("own airship is unavailable for unloading");
        return;
    }
    Pickup pickup;
    if (findVehiclePickup(15.0f, 19300, 0, pickup)) {
        startWalk(State::WalkUnload, pickup);
        return;
    }
    beginPickupSearch(State::WalkUnload, 15.0f, 19300, 0);
}

void startSaleWalk() {
    Pickup pickup = { -1, saleX, saleY, saleZ };
    Pickup live;
    if (findPickup(1559, saleX, saleY, saleZ, 2.0f, live)) {
        pickup.id = live.id;
    }
    startWalk(State::WalkSell, pickup);
}

// Пикап мог быть взят по координатам (id = -1) — подтягиваем SAMP-id перед отправкой.
void refreshTargetId() {
    if (target.id >= 0) {
        return;
    }
    Pickup live;
    if (state == State::WalkBuy
        && findPickup(3632, target.x, target.y, target.z, 12.0f, live)) {
        target.id = live.id;
    } else if (state == State::WalkSell
        && findPickup(1559, target.x, target.y, target.z, 3.0f, live)) {
        target.id = live.id;
    }
}

void moveToward(const Pickup& pickup) {
    actor_info* actor = flight::CurrentActor();
    if (!actor || !actor->base.matrixStruct || !SF || !SF->getGame()) {
        stop("player movement API is unavailable");
        return;
    }
    if (game_events::PlayerFrozen()) {
        // Сервер заморозил игрока (RPC TogglePlayerControllable) — ждём разморозки.
        SF->getGame()->emulateGTAKey(0, 0);
        SF->getGame()->emulateGTAKey(1, 0);
        SF->getGame()->emulateGTAKey(16, 0);
        stateStarted = GetTickCount();
        return;
    }
    const float dx = pickup.x - actor->base.coords[0];
    const float dy = pickup.y - actor->base.coords[1];
    const float distance = std::sqrt(dx * dx + dy * dy);
    if (distance <= 0.55f) {
        SF->getGame()->emulateGTAKey(0, 0);
        SF->getGame()->emulateGTAKey(1, 0);
        SF->getGame()->emulateGTAKey(16, 0);
        refreshTargetId();
        if (target.id >= 0 && SF->getSAMP()) {
            SF->getSAMP()->sendPickedUpPickup(target.id);
        }
        if (state == State::WalkBuy) {
            state = State::WaitBuy;
        } else if (state == State::WalkLoad) {
            state = State::WaitLoad;
        } else if (state == State::WalkUnload) {
            state = State::WaitUnload;
        } else if (state == State::WalkSell) {
            state = State::WaitSell;
        }
        stateStarted = GetTickCount();
        nextAction = 0;
        return;
    }
    if (static_cast<DWORD>(GetTickCount() - stateStarted) > stepTimeout) {
        stop("foot movement timed out before reaching a pickup");
        return;
    }

    const MATRIX4X4* matrix = actor->base.matrixStruct;
    const float invDistance = 1.0f / distance;
    const float directionX = dx * invDistance;
    const float directionY = dy * invDistance;
    const float right = directionX * matrix->right.X + directionY * matrix->right.Y;
    const float forward = directionX * matrix->at.X + directionY * matrix->at.Y;
    const int power = distance > 1.5f ? 255 : 110;
    SF->getGame()->emulateGTAKey(0,
        static_cast<int>(std::clamp(right * power, -255.0f, 255.0f)));
    SF->getGame()->emulateGTAKey(1,
        static_cast<int>(std::clamp(-forward * power, -255.0f, 255.0f)));
    SF->getGame()->emulateGTAKey(16, distance > 3.0f ? 255 : 0);
}

// Как в Lua findDialogLine: строки разбиваются по \r\n, пустые не считаются,
// поэтому индекс ответа диалога не сбивается на пустых строках.
bool chooseLine(const std::string& text, std::initializer_list<const char*> needles,
    int& line) {
    std::size_t start = 0;
    int index = 0;
    while (start <= text.size()) {
        const std::size_t end = text.find_first_of("\r\n", start);
        const std::string current = text.substr(start,
            end == std::string::npos ? std::string::npos : end - start);
        if (!current.empty()) {
            for (const char* needle : needles) {
                if (needle && current.find(needle) != std::string::npos) {
                    line = index;
                    return true;
                }
            }
            ++index;
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
        if (text[end] == '\r' && start < text.size() && text[start] == '\n') {
            ++start;
        }
    }
    return false;
}

// Строка диалога по индексу с учётом пропуска пустых строк (как в Lua).
bool lineAt(const std::string& text, int index, std::string& out) {
    std::size_t start = 0;
    int current = 0;
    while (start <= text.size()) {
        const std::size_t end = text.find_first_of("\r\n", start);
        const std::string line = text.substr(start,
            end == std::string::npos ? std::string::npos : end - start);
        if (!line.empty()) {
            if (current == index) {
                out = line;
                return true;
            }
            ++current;
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
        if (text[end] == '\r' && start < text.size() && text[start] == '\n') {
            ++start;
        }
    }
    return false;
}

void respond(int dialogId, int button, int line) {
    const DWORD now = GetTickCount();
    if (dialogId == lastRespondDialog && static_cast<DWORD>(now - lastRespondAt) < 1500) {
        return;
    }
    lastRespondDialog = dialogId;
    lastRespondAt = now;
    char emptyInput[] = "";
    if (SF && SF->getSAMP()) {
        SF->getSAMP()->sendDialogResponse(static_cast<std::uint16_t>(dialogId),
            static_cast<std::uint8_t>(button), static_cast<std::uint16_t>(line), emptyInput);
    }
}

void beginCycle() {
    if (flight::IsActive()) {
        log("cannot start while another route is playing");
        return;
    }
    if (sessionStartedAt == 0) {
        sessionStartedAt = GetTickCount();
    }
    ownVehicle = flight::CurrentVehicle();
    if (!ownVehicle) {
        activeFlag.store(true);
        state = State::WaitVehicle;
        stateStarted = GetTickCount();
        log("started; waiting for the airship");
        return;
    }

    activeFlag.store(true);
    if (SF && SF->getSAMP()) {
        // Диагностика: пулы через шим getInfo() никогда не использовались,
        // а без них не работают идентификация транспорта и поиск пикапов.
        stSAMP* info = SF->getSAMP()->getInfo();
        SF->Log("NexaOilBot SF: diag pools=%p", info ? info->pools : nullptr);
    }
    std::string error;
    const int barrels = menu_pages::BarrelCount();
    if (barrels >= 23) {
        // Lua CYCLE_NextRig: полный бак — сразу на пирс (обратный маршрут).
        const float pierDx = ownVehicle->base.coords[0] - pierX;
        const float pierDy = ownVehicle->base.coords[1] - pierY;
        if (pierDx * pierDx + pierDy * pierDy < 30.0f * 30.0f) {
            startMenuWait(State::WaitPierMenu);
            log("barrel limit reached; opening the pier menu");
            return;
        }
        float pierRouteDistance = 0.0f;
        if (!chooseNearestRoute(currentRig, currentRoute, pierRouteDistance, error)) {
            stop(error.c_str());
            return;
        }
        startFlight(true);
        if (activeFlag.load()) {
            log("barrel limit reached; flying back to the pier");
        }
        return;
    }

    float nearestRigDistance = 0.0f;
    if (chooseNearestRoute(currentRig, currentRoute, nearestRigDistance, error)
        && nearestRigDistance < 25.0f) {
        startMenuWait(State::WaitRigMenu);
        log("already at a water rig; starting its barrel step");
        return;
    }
    if (!chooseRoute(false, currentRig, currentRoute, error)) {
        stop(error.c_str());
        return;
    }
    carrying = false;
    startFlight(false);
    if (activeFlag.load()) {
        log("started: flying to the selected water rig");
    }
}

void tryEnterVehicle(State enterState) {
    if (isInOwnVehicle()) {
        if (enterState == State::EnterForReturn) {
            // Lua: после посадки открываем меню «Продажа нефти на пирсе».
            startMenuWait(State::WaitRigSellMenu);
            log("seated; opening the pier-sale menu");
        } else if (enterState == State::EnterForRigMenu) {
            startMenuWait(State::WaitRigMenu);
            log("seated; reopening the rig menu");
        } else {
            int nextRig = 0;
            std::vector<routes::Frame> nextRoute;
            std::string error;
            if (!chooseRoute(true, nextRig, nextRoute, error)) {
                stop(error.c_str());
                return;
            }
            currentRig = nextRig;
            currentRoute.swap(nextRoute);
            startFlight(false);
        }
        return;
    }

    int id = 0;
    if (!currentVehicleId(id) || !SF || !SF->getSAMP()) {
        stop("could not identify the owned airship to re-enter");
        return;
    }
    if (static_cast<LONG>(GetTickCount() - nextAction) < 0) {
        return;
    }
    SF->getSAMP()->sendEnterVehicle(static_cast<std::uint16_t>(id), 0);
    nextAction = GetTickCount() + 1500;
    if (static_cast<DWORD>(GetTickCount() - stateStarted) > 12000) {
        stop("could not re-enter the airship");
    }
}

void requestExit(State exitState) {
    if (flight::CurrentVehicle() != ownVehicle) {
        if (SF) {
            SF->Log("NexaOilBot SF: exit: player is out of the vehicle");
        }
        if (exitState == State::ExitRig) {
            // Lua CYCLE_AfterMenuRig: если бочка уже в руках — сразу к погрузке.
            if (carrying) {
                startLoadWalk();
            } else {
                startBuyWalk();
            }
        } else {
            startUnloadWalk();
        }
        return;
    }
    // Точно как lua AP_ExitCar: setCarForwardSpeed 0 -> wait(400) ->
    // pressEnterExit (pad 15 на 50-100 мс) -> ждём высадки, повторяем.
    // sendExitVehicle RPC не используется — он и давал краш.
    if (static_cast<DWORD>(GetTickCount() - stateStarted) > 10000) {
        stop("did not exit the airship after choosing the business menu");
        return;
    }
    if (static_cast<LONG>(GetTickCount() - nextAction) < 0) {
        return;
    }
    switch (exitPhase) {
    case 0:
        exitPhase = 1;
        flight::ZeroMotion(ownVehicle);
        nextAction = GetTickCount() + 400;
        if (SF) {
            SF->Log("NexaOilBot SF: exit: speed zeroed, wait 400 ms");
        }
        return;
    case 1:
        if (game_events::UiBlocking() || game_events::PlayerFrozen()) {
            nextAction = GetTickCount() + 500;
            return;
        }
        if (exitPresses >= 2) {
            // Больше не жмём: клавиша 15 — переключатель «выйти/зайти»,
            // повторные нажатия возвращают персонажа обратно в ТС (lua жмёт 1 раз).
            exitPhase = 3;
            nextAction = GetTickCount() + 1000;
            return;
        }
        if (SF && SF->getGame()) {
            SF->getGame()->emulateGTAKey(15, 255);
        }
        ++exitPresses;
        exitPhase = 2;
        nextAction = GetTickCount() + 100;
        if (SF) {
            SF->Log("NexaOilBot SF: exit: press enter/exit key (pad 15), press %d", exitPresses);
        }
        return;
    case 2:
        if (SF && SF->getGame()) {
            SF->getGame()->emulateGTAKey(15, 0);
        }
        exitPhase = 3;
        // Длинная пауза: даём высадке завершиться и сработать детект через
        // CurrentVehicle() в начале requestExit, иначе повторный press
        // перезайдет персонажа обратно.
        nextAction = GetTickCount() + 4000;
        return;
    default:
        if (exitPresses < 2) {
            exitPhase = 1;
            nextAction = GetTickCount() + 200;
        } else {
            nextAction = GetTickCount() + 1000;
        }
        return;
    }
}
}

void cycle::Toggle() {
    toggleRequested.store(true);
}

bool cycle::IsActive() {
    return activeFlag.load();
}

const char* cycle::StageName() {
    switch (state) {
    case State::Idle: return u8"Ожидает запуска";
    case State::WaitVehicle: return u8"Ждёт посадки в дирижабль";
    case State::ToRig: return u8"Летит к вышке";
    case State::WaitRigMenu: return u8"Открывает меню вышки";
    case State::WaitRigSellMenu: return u8"Меню: продажа на вышке";
    case State::ExitRig: return u8"Ждёт высадки у вышки";
    case State::WalkBuy: return u8"Идёт покупать бочку";
    case State::WaitBuy: return u8"Ждёт покупки бочки";
    case State::WalkLoad: return u8"Идёт к месту погрузки";
    case State::WaitLoad: return u8"Ждёт погрузки";
    case State::EnterForReturn: return u8"Садится в дирижабль";
    case State::ToPier: return u8"Летит к пирсу";
    case State::WaitPierMenu: return u8"Открывает меню пирса";
    case State::ExitPier: return u8"Ждёт высадки у пирса";
    case State::WalkUnload: return u8"Идёт за бочкой на пирсе";
    case State::WaitUnload: return u8"Ждёт разгрузки";
    case State::WalkSell: return u8"Идёт продавать бочку";
    case State::WaitSell: return u8"Сдаёт бочку";
    case State::EnterForNext: return u8"Садится в дирижабль";
    case State::EnterForRigMenu: return u8"Садится в дирижабль";
    }
    return "-";
}

int cycle::CurrentRig() {
    return currentRig;
}

unsigned long cycle::SessionSeconds() {
    if (sessionStartedAt == 0) {
        return 0;
    }
    const DWORD elapsed = GetTickCount() - sessionStartedAt;
    return static_cast<unsigned long>(elapsed / 1000u);
}

void cycle::Tick() {
    if (toggleRequested.exchange(false)) {
        if (activeFlag.load()) {
            stop("stopped by user");
        } else {
            beginCycle();
        }
    }
    if (!activeFlag.load()) {
        return;
    }

    const DWORD now = GetTickCount();
    if (now - lastHeartbeat > 5000) {
        lastHeartbeat = now;
        if (SF) {
            SF->Log("NexaOilBot SF: heartbeat, state=%s", StageName());
        }
    }
    if (keyReleaseAt != 0 && static_cast<LONG>(now - keyReleaseAt) >= 0) {
        releaseMenuKey();
        if (altKeyDown) {
            keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
            altKeyDown = false;
        }
        keyReleaseAt = 0;
    }

    if (state == State::WaitVehicle) {
        if (flight::CurrentVehicle()) {
            beginCycle();
        }
        return;
    }

    if ((state == State::ToRig || state == State::ToPier) && flight::TakeCompleted()) {
        if (state == State::ToRig) {
            startMenuWait(State::WaitRigMenu);
            log("landed; pressing the vehicle menu key to open the rig menu");
        } else {
            startMenuWait(State::WaitPierMenu);
            log("landed; pressing the vehicle menu key to open the pier menu");
        }
        // Даём серверу синкнуть полную остановку, как в Lua (waitFullStop+wait).
        nextAction = now + 400;
    }

    if (state == State::WaitRigMenu || state == State::WaitRigSellMenu
        || state == State::WaitPierMenu) {
        if (static_cast<DWORD>(now - stateStarted) > 12000) {
            stop("business menu did not open");
            return;
        }
        if (static_cast<LONG>(now - nextAction) >= 0) {
            if (menuRetries >= 4) {
                stop("business menu retry limit reached");
                return;
            }
            pressVehicleMenu();
            ++menuRetries;
            nextAction = now + 1800;
        }
        return;
    }

    if (state == State::ExitRig || state == State::ExitPier) {
        requestExit(state);
        return;
    }
    if (state == State::EnterForReturn || state == State::EnterForNext
        || state == State::EnterForRigMenu) {
        tryEnterVehicle(state);
        return;
    }

    // Поиск пикапа с повторами (Lua: до 3 секунд, затем восстановление меню).
    if (pickupSearchActive) {
        Pickup found;
        if (findVehiclePickup(searchRadius, searchModelA, searchModelB, found)) {
            pickupSearchActive = false;
            startWalk(searchState, found);
            return;
        }
        if (static_cast<LONG>(now - pickupSearchUntil) >= 0) {
            pickupSearchActive = false;
            if (searchState == State::WalkLoad) {
                recoverLoadPickup();
            } else {
                stop("unloading pickup (model 19300) was not found near the airship");
            }
        }
        return;
    }

    // Пикап погрузки пропал — даём время на восстановление (Lua markerStable).
    if ((state == State::WalkLoad || state == State::WaitLoad)
        && !slotDialogResponded && target.id >= 0 && !pickupExists(target.id)) {
        if (pickupMissingSince == 0) {
            pickupMissingSince = now;
        } else if (now - pickupMissingSince > 2000) {
            pickupMissingSince = 0;
            recoverLoadPickup();
            return;
        }
    } else if (pickupMissingSince != 0) {
        pickupMissingSince = 0;
    }

    if (state == State::WalkBuy || state == State::WalkLoad
        || state == State::WalkUnload || state == State::WalkSell) {
        moveToward(target);
        return;
    }

    if (state == State::WaitBuy || state == State::WaitLoad
        || state == State::WaitUnload || state == State::WaitSell) {
        // Как в Lua: покупка, погрузка и выгрузка подтверждаются за 12 секунд.
        const DWORD timeout = state == State::WaitSell ? 15000 : 12000;
        if (static_cast<DWORD>(now - stateStarted) > timeout) {
            stop("server did not confirm the barrel action");
            return;
        }
        // Ушли от пикапа — возвращаемся (Lua moveTo внутри цикла ожидания).
        actor_info* actor = flight::CurrentActor();
        if (actor) {
            const float driftDx = target.x - actor->base.coords[0];
            const float driftDy = target.y - actor->base.coords[1];
            const float drift = std::sqrt(driftDx * driftDx + driftDy * driftDy);
            if (drift > (state == State::WaitBuy ? 0.6f : 0.7f)) {
                if (state == State::WaitBuy) {
                    state = State::WalkBuy;
                } else if (state == State::WaitLoad) {
                    state = State::WalkLoad;
                } else if (state == State::WaitUnload) {
                    state = State::WalkUnload;
                } else {
                    state = State::WalkSell;
                }
                stateStarted = now;
                nextAction = 0;
                slotDialogResponded = false;
                pickupMissingSince = 0;
                return;
            }
        }
        if (static_cast<LONG>(now - nextAction) >= 0) {
            pressAction();
            // Lua повторяет pickedUpPickup каждые 120 мс при погрузке/выгрузке/продаже.
            if (state == State::WaitSell && target.id < 0) {
                Pickup live;
                if (findPickup(1559, saleX, saleY, saleZ, 3.0f, live)) {
                    target.id = live.id;
                }
            }
            if (state != State::WaitBuy && target.id >= 0 && SF && SF->getSAMP()) {
                SF->getSAMP()->sendPickedUpPickup(target.id);
            }
            nextAction = now + 900;
        }
    }
}

void cycle::OnDialog(int dialogId, const std::string& title, const std::string& text) {
    if (dialogId == 19999 && contains(text, "Вы были кикнуты")) {
        // Печатаем текст кика — по нему видна причина (античит/телепорт/скорость).
        if (SF) {
            SF->Log("NexaOilBot SF: kick dialog text: %s", text.c_str());
        }
        if (activeFlag.load()) {
            stop("server ended the session");
        } else if (flight::IsActive()) {
            flight::Stop("server ended the session");
        }
        return;
    }
    if (!activeFlag.load()) {
        return;
    }
    if (state == State::WaitRigMenu || state == State::WaitPierMenu
        || state == State::WaitRigSellMenu) {
        // Видим все диалоги, пока ждём меню, — иначе непонятно, пришёл ли он вообще.
        if (SF) {
            SF->Log("NexaOilBot SF: cycle dialog while waiting for menu (id=%u, title=%s).",
                static_cast<unsigned int>(dialogId), title.c_str());
        }
    }
    const bool businessMenu = dialogId == 27051
        || contains(text, u8"нефтебочек")
        || contains(text, u8"погрузку/разгрузку")
        || contains(text, u8"Продажа нефти на пирсе");
    if ((state == State::WaitRigMenu || state == State::WaitPierMenu) && businessMenu) {
        int line = -1;
        // Как в Lua: сначала основные пункты меню, затем общий фолбэк.
        if (!chooseLine(text, {"Начать погрузку/разгрузку водных нефтебочек",
                "погрузку/разгрузку водных", "водных нефтебочек"}, line)
            && !chooseLine(text, {"водных", "нефтебочек", "погрузку", "разгрузку", "пирсе"},
                line)) {
            respond(dialogId, 0, 0);
            stop("business menu has no loading option");
            return;
        }
        std::string chosenLine;
        const bool sellSelected = lineAt(text, line, chosenLine)
            && (contains(chosenLine, "Продажа нефти на пирсе")
                || contains(chosenLine, "нефти на пирсе"));
        respond(dialogId, 1, line);
        if (sellSelected) {
            // Lua: выбранный пункт — продажа нефти на пирсе, сразу летим на пирс.
            cycleAction = 's';
            log("business menu opened; selected the pier-sale option");
            startFlight(true);
            return;
        }
        cycleAction = state == State::WaitPierMenu ? 'u' : 'l';
        log("business menu opened; selected the load/unload option");
        state = state == State::WaitPierMenu ? State::ExitPier : State::ExitRig;
        stateStarted = GetTickCount();
        nextAction = GetTickCount() + 350;
        exitPhase = 0;
        exitPresses = 0;
        return;
    }
    if (state == State::WaitRigSellMenu && businessMenu) {
        int line = -1;
        if (!chooseLine(text, {"Продажа нефти на пирсе", "нефти на пирсе"}, line)
            && !chooseLine(text, {"водных", "нефтебочек", "погрузку", "разгрузку", "пирсе"},
                line)) {
            respond(dialogId, 0, 0);
            stop("business menu has no pier-sale option");
            return;
        }
        respond(dialogId, 1, line);
        cycleAction = 's';
        log("rig menu opened; selected the pier-sale option");
        startFlight(true);
        return;
    }
    if (businessMenu && (state == State::ExitRig || state == State::ExitPier)) {
        // Дубль бизнес-меню после выбора пункта: не отвечаем, просто игнорируем.
        log("duplicate business dialog ignored");
        return;
    }
    if ((state == State::WaitBuy || state == State::WalkBuy)
        && (dialogId == 978
            || contains(title, "Покупка бочки")
            || contains(text, "купить бочку")
            || contains(text, "Купить бочку")
            || contains(text, "100.0 л"))) {
        respond(dialogId, 1, 0);
        state = State::WaitBuy;
        stateStarted = GetTickCount();
        nextAction = GetTickCount() + 12000;
        return;
    }
    const bool slotDialog = dialogId == 27282
        || contains(title, "Бочки в транспорте");
    if (slotDialog && (state == State::WaitLoad || state == State::WaitUnload
        || state == State::WalkLoad || state == State::WalkUnload)) {
        // Как в Lua: действие берётся из бизнес-меню, иначе — из состояния.
        const char* action = nullptr;
        if (cycleAction == 'u') {
            action = "Забрать";
        } else if (cycleAction == 'l') {
            action = "Положить";
        } else {
            action = (state == State::WaitUnload || state == State::WalkUnload)
                ? "Забрать" : "Положить";
        }
        int line = -1;
        if (chooseLine(text, {action}, line)) {
            respond(dialogId, 1, line);
            slotDialogResponded = true;
            return;
        }
        // Lua закрывает диалог и продолжает ждать подтверждения (таймаут 12 с).
        respond(dialogId, 0, 0);
        if (SF) {
            SF->Log("NexaOilBot SF: cycle slot dialog has no \"%s\" line (state=%s).",
                action, StageName());
        }
        return;
    }
    // Lua: неожиданные диалоги бизнеса закрываются, чтобы не блокировать цикл.
    // 27051 здесь не закрываем: он обработан выше (выбор или игнор дубля).
    if (dialogId == 25380 || dialogId == 978 || dialogId == 27282) {
        respond(dialogId, 0, 0);
        log("closed an unexpected business dialog");
    }
}

void cycle::OnServerMessage(const std::string& message) {
    if (!activeFlag.load()) {
        return;
    }
    if (state == State::WaitRigMenu || state == State::WaitPierMenu
        || state == State::WaitRigSellMenu || state == State::ExitRig
        || state == State::ExitPier) {
        // Видны предупреждения сервера во время швартовки/высадки.
        if (SF) {
            SF->Log("NexaOilBot SF: server message while docking: %s", message.c_str());
        }
    }
    // Сервер требует полной остановки перед открытием меню — жмём «2» повторно.
    if (contains(message, "Требуется полная остановка")
        && (state == State::WaitRigMenu || state == State::WaitPierMenu)) {
        nextAction = GetTickCount() + 2000;
        log("server asked for a full stop; pressing the menu key again");
        return;
    }
    if ((state == State::WaitBuy || state == State::WalkBuy)
        && contains(message, u8"Вы успешно купили бочку.")) {
        carrying = true;
        startLoadWalk();
        return;
    }
    if (state == State::WaitBuy
        && (contains(message, u8"уже есть бочка")
            || contains(message, u8"в руках бочка")
            || contains(message, u8"бочка уже у вас"))) {
        carrying = true;
        startLoadWalk();
        return;
    }
    if ((state == State::WaitBuy || state == State::WalkBuy || state == State::WaitRigMenu)
        && (contains(message, u8"недостаточно бочек")
            || contains(message, u8"недостаточно нефти")
            || contains(message, u8"нет бочек с топливом"))) {
        const auto rigs = menu_pages::Rigs();
        for (const menu_pages::RigInfo& rig : rigs) {
            if (rig.id == currentRig && rig.known) {
                menu_pages::UpdateRig(currentRig, 0, rig.max, rig.owner);
                break;
            }
        }
        state = State::EnterForNext;
        stateStarted = GetTickCount();
        nextAction = 0;
        log("rig is empty; moving to another one");
        return;
    }
    if ((state == State::WaitLoad || state == State::WalkLoad)
        && (contains(message, u8"Вы успешно загрузили бочку.")
            || contains(message, "У Вас в руках нет водной нефтебочки!"))) {
        carrying = false;
        pickupMissingSince = 0;
        if (menu_pages::BarrelCount() >= 23) {
            state = State::EnterForReturn;
            stateStarted = GetTickCount();
            nextAction = 0;
        } else {
            startBuyWalk();
        }
        return;
    }
    if ((state == State::WaitUnload || state == State::WalkUnload)
        && (contains(message, u8"Вы забрали бочку")
            || contains(message, u8"успешно забрал бочку")
            || contains(message, u8"успешно разгрузили")
            || contains(message, u8"успешно выгрузили")
            || contains(message, "Вы взяли бочку")
            || contains(message, "уже есть бочка"))) {
        carrying = true;
        startSaleWalk();
        return;
    }
    if (state == State::WaitSell
        && (contains(message, u8"успешно продали бочку")
            || contains(message, u8"успешно продали бочку с"))) {
        carrying = false;
        if (menu_pages::BarrelCount() > 0) {
            startUnloadWalk();
        } else {
            state = State::EnterForNext;
            stateStarted = GetTickCount();
            nextAction = 0;
        }
    }
}

// Сервер переместил игрока/транспорт (RPC SetPlayerPos / SetVehiclePos) —
// как в Lua OWN.serverOverride: останавливаем автопилот и цикл.
void cycle::OnServerOverride() {
    // Мы сами только что переставили транспорт (старт маршрута) — сервер
    // отвечает SetVehiclePos на наш телепорт, это не внешнее вмешательство.
    if (static_cast<LONG>(GetTickCount() - flight::ServerOverrideGraceUntil()) < 0) {
        log("server move ignored: own route-start reposition grace");
        return;
    }
    if (flight::IsActive()) {
        flight::Stop("server moved the player");
    }
    if (activeFlag.load()) {
        stop("server moved the player; cycle stopped");
    }
}
