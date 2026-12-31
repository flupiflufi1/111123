#include "game_events.h"

#include "menu_pages.h"
#include "plugin.h"
#include "cycle.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <limits>
#include <mutex>
#include <regex>
#include <string>
#include <vector>

namespace {
enum class EventType {
    ServerMessage,
    ShowDialog
};

enum class GpsStage {
    Idle,
    WaitingForCategory,
    WaitingForRigs
};

struct GameEvent {
    EventType type;
    std::uint16_t dialogId = 0;
    std::uint8_t dialogStyle = 0;
    std::string text;
    std::string title;
};

std::mutex eventMutex;
std::deque<GameEvent> pendingEvents;
SFRakNet* rakNet = nullptr;
bool callbackRegistered = false;
bool eventQueueOverflowed = false;
std::atomic<bool> gpsRequestRequested{ false };
std::atomic<GpsStage> gpsStage{ GpsStage::Idle };
DWORD gpsRequestDue = 0;
DWORD gpsLastRequest = 0;
DWORD autoGpsDue = 0;
DWORD gpsLastSuccess = 0;
DWORD gpsNextAuto = 0;
std::atomic<DWORD> gpsParentCloseUntil{ 0 };
std::atomic<bool> serverOverrideRequested{ false };
std::atomic<DWORD> frozenUntil{ 0 };
bool autoGpsRequested = false;
constexpr std::size_t maxPendingEvents = 128;
constexpr int maxRpcStringLength = 4096;
using GetDialogInfoProc = stDialogInfo* (__thiscall *)(SFSAMP*);
using CloseDialogProc = void (__thiscall *)(stDialogInfo*, int);
using GetPlayersProc = stPlayerPool* (__thiscall *)(SFSAMP*);
using SayProc = void (__thiscall *)(stLocalPlayer*, char*);
constexpr const char* getDialogInfoExport = "?getDialog@SFSAMP@@QAEPAUDialogInfo@@XZ";
constexpr const char* closeDialogExport = "?Close@DialogInfo@@QAEXH@Z";
constexpr const char* getPlayersExport = "?getPlayers@SFSAMP@@QAEPAUPlayerPool@@XZ";
constexpr const char* sayExport = "?Say@LocalPlayer@@QAEXPAD@Z";

std::string cp1251ToUtf8(const std::string& text) {
    if (text.empty()) {
        return {};
    }

    const int wideLength = MultiByteToWideChar(
        1251, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (wideLength <= 0) {
        return {};
    }

    std::vector<wchar_t> wide(static_cast<std::size_t>(wideLength));
    if (MultiByteToWideChar(
        1251, 0, text.data(), static_cast<int>(text.size()),
        wide.data(), wideLength) != wideLength) {
        return {};
    }

    const int utf8Length = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), wideLength, nullptr, 0, nullptr, nullptr);
    if (utf8Length <= 0) {
        return {};
    }

    std::string utf8(static_cast<std::size_t>(utf8Length), '\0');
    if (WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), wideLength,
        &utf8[0], utf8Length, nullptr, nullptr) != utf8Length) {
        return {};
    }
    return utf8;
}

std::string stripColorTags(const std::string& text) {
    std::string result;
    result.reserve(text.size());
    for (std::size_t index = 0; index < text.size();) {
        if (text[index] == '{' && index + 7 < text.size() && text[index + 7] == '}') {
            bool isColor = true;
            for (std::size_t digit = index + 1; digit < index + 7; ++digit) {
                const unsigned char value = static_cast<unsigned char>(text[digit]);
                if (!((value >= '0' && value <= '9')
                    || (value >= 'a' && value <= 'f')
                    || (value >= 'A' && value <= 'F'))) {
                    isColor = false;
                    break;
                }
            }
            if (isColor) {
                index += 8;
                continue;
            }
        }
        result.push_back(text[index++]);
    }
    return result;
}

bool readString32(BitStream& stream, std::string& value) {
    std::int32_t length = 0;
    if (!stream.Read(length) || length < 0 || length > maxRpcStringLength
        || stream.GetNumberOfUnreadBits() < length * 8) {
        return false;
    }

    value.assign(static_cast<std::size_t>(length), '\0');
    return length == 0 || stream.Read(&value[0], length);
}

bool readString8(BitStream& stream, std::string& value) {
    std::uint8_t length = 0;
    if (!stream.Read(length) || stream.GetNumberOfUnreadBits() < length * 8) {
        return false;
    }

    value.assign(length, '\0');
    return length == 0 || stream.Read(&value[0], length);
}

void enqueue(GameEvent&& event) {
    std::lock_guard<std::mutex> lock(eventMutex);
    if (pendingEvents.size() >= maxPendingEvents) {
        eventQueueOverflowed = true;
        return;
    }
    pendingEvents.emplace_back(std::move(event));
}

bool readServerMessage(BitStream& stream) {
    std::uint32_t color = 0;
    std::string message;
    if (!stream.Read(color) || !readString32(stream, message)) {
        return false;
    }
    (void)color;
    enqueue({ EventType::ServerMessage, 0, 0, cp1251ToUtf8(message), {} });
    return true;
}

bool readDialog(BitStream& stream, bool& suppress) {
    std::uint16_t dialogId = 0;
    std::uint8_t style = 0;
    std::string title;
    std::string button1;
    std::string button2;
    if (!stream.Read(dialogId) || !stream.Read(style)
        || !readString8(stream, title)
        || !readString8(stream, button1)
        || !readString8(stream, button2)) {
        return false;
    }

    if (!rakNet) {
        return false;
    }
    char textBuffer[maxRpcStringLength + 1] = {};
    rakNet->DecodeString(textBuffer, maxRpcStringLength, &stream);
    textBuffer[maxRpcStringLength] = '\0';

    GameEvent event = {};
    event.type = EventType::ShowDialog;
    event.dialogId = dialogId;
    event.dialogStyle = style;
    event.title = cp1251ToUtf8(title);
    event.text = cp1251ToUtf8(textBuffer);
    const GpsStage stage = gpsStage.load();
    const DWORD closeUntil = gpsParentCloseUntil.load();
    suppress = (stage == GpsStage::WaitingForCategory && dialogId == 25309)
        || (stage == GpsStage::WaitingForRigs && dialogId == 1727)
        || (closeUntil != 0 && static_cast<LONG>(GetTickCount() - closeUntil) < 0
            && dialogId == 25309);
    // Как в Lua sampev.onShowDialog -> return false: диалоги цикла игрок не
    // видит, бот обрабатывает и отвечает на них программно. Событие всё равно
    // попадает в очередь (enqueue ниже), просто RPC не доходит до SA-MP.
    if (cycle::IsActive()) {
        const bool businessDialog = dialogId == 27051
            || event.text.find(u8"нефтебочек") != std::string::npos
            || event.text.find(u8"погрузку/разгрузку") != std::string::npos;
        const bool buyDialog = dialogId == 978
            || event.title.find(u8"Покупка бочки") != std::string::npos
            || event.text.find(u8"купить бочку") != std::string::npos
            || event.text.find(u8"Купить бочку") != std::string::npos;
        const bool slotDialog = dialogId == 27282
            || event.title.find(u8"Бочки в транспорте") != std::string::npos;
        if (businessDialog || buyDialog || slotDialog) {
            suppress = true;
        }
    }
    enqueue(std::move(event));
    return true;
}

bool __stdcall incomingRpcCallbackImpl(stRakNetHookParams* params) {
    if (!params || !params->bitStream) {
        return true;
    }

    const int bitsUsed = params->bitStream->GetNumberOfBitsUsed();
    if (bitsUsed <= 0 || bitsUsed > maxRpcStringLength * 8 + 512) {
        return true;
    }
    const unsigned int bytesUsed = static_cast<unsigned int>((bitsUsed + 7) / 8);
    BitStream stream(params->bitStream->GetData(), bytesUsed, true);
    stream.SetReadOffset(params->bitStream->GetReadOffset());

    if (params->packetId == RPC_ScrClientMessage) {
        readServerMessage(stream);
    } else if (params->packetId == RPC_ScrShowDialog) {
        bool suppress = false;
        if (readDialog(stream, suppress) && suppress) {
            return false;
        }
    } else if (params->packetId == RPC_ScrSetPlayerPos
        || params->packetId == RPC_ScrSetVehiclePos) {
        // Как в Lua onSetPlayerPos/onSetVehiclePosition: сервер переместил игрока.
        serverOverrideRequested.store(true);
    } else if (params->packetId == RPC_ScrTogglePlayerControllable) {
        // Как в Lua onTogglePlayerControllable: управление заблокировано на 30 с.
        std::uint8_t controllable = 1;
        if (stream.Read(controllable)) {
            frozenUntil.store(controllable ? 0 : GetTickCount() + 30000);
        }
    }
    return true;
}

bool __stdcall incomingPacketCallbackImpl(stRakNetHookParams* params) {
    constexpr int packetIdCef = 220;
    if (!params || !params->bitStream || params->packetId != packetIdCef) {
        return true;
    }

    const int bitsUsed = params->bitStream->GetNumberOfBitsUsed();
    if (bitsUsed <= 0 || bitsUsed > maxRpcStringLength * 8 + 512) {
        return true;
    }
    const unsigned int bytesUsed = static_cast<unsigned int>((bitsUsed + 7) / 8);
    BitStream stream(params->bitStream->GetData(), bytesUsed, true);
    stream.SetReadOffset(params->bitStream->GetReadOffset());

    std::string payload;
    bool parsed = false;
    for (;;) {
        stream.IgnoreBits(8);
        std::int8_t marker = 0;
        if (!stream.Read(marker) || marker != 17) {
            break;
        }
        stream.IgnoreBits(32);
        std::int16_t length = 0;
        std::int8_t extra = 0;
        if (!stream.Read(length) || !stream.Read(extra) || length <= 0) {
            break;
        }
        if (extra != 0) {
            if (!rakNet) {
                break;
            }
            char buffer[maxRpcStringLength + 1] = {};
            rakNet->DecodeString(buffer, maxRpcStringLength, &stream);
            buffer[maxRpcStringLength] = '\0';
            payload.assign(buffer);
            parsed = true;
        } else {
            if (stream.GetNumberOfUnreadBits() < static_cast<int>(length) * 8) {
                break;
            }
            payload.resize(static_cast<std::size_t>(length));
            if (!stream.Read(&payload[0], length)) {
                break;
            }
            parsed = true;
        }
        break;
    }

    if (parsed && !payload.empty()) {
        menu_pages::HandleCefEvent(payload);
    }
    return true;
}

// Обёртки колбэков: исключение не должно пересечь границу MSVC-кода SA-MP —
// иначе std::terminate и молчаливый краш игры без всякого лога.
bool __stdcall incomingRpcCallback(stRakNetHookParams* params) {
    try {
        return incomingRpcCallbackImpl(params);
    } catch (const std::exception& e) {
        if (SF) {
            SF->Log("NexaOilBot SF: RPC callback exception: %s", e.what());
        }
    } catch (...) {
        if (SF) {
            SF->Log("NexaOilBot SF: RPC callback unknown exception");
        }
    }
    return true;
}

bool __stdcall incomingPacketCallback(stRakNetHookParams* params) {
    try {
        return incomingPacketCallbackImpl(params);
    } catch (const std::exception& e) {
        if (SF) {
            SF->Log("NexaOilBot SF: packet callback exception: %s", e.what());
        }
    } catch (...) {
        if (SF) {
            SF->Log("NexaOilBot SF: packet callback unknown exception");
        }
    }
    return true;
}

bool isRelevantDialog(const GameEvent& event) {
    return event.dialogId == 978 || event.dialogId == 1727
        || event.dialogId == 19999 || event.dialogId == 25309
        || event.dialogId == 27051 || event.dialogId == 27282;
}

bool contains(const std::string& text, const char* value) {
    return text.find(value) != std::string::npos;
}

bool findLine(const std::string& text, const char* needle, int& lineIndex) {
    int index = 0;
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t end = text.find_first_of("\r\n", start);
        const std::string line = text.substr(start,
            end == std::string::npos ? std::string::npos : end - start);
        if (line.empty()) {
            if (end == std::string::npos) {
                break;
            }
            start = end + 1;
            if (text[end] == '\r' && start < text.size() && text[start] == '\n') {
                ++start;
            }
            continue;
        }
        if (contains(stripColorTags(line), needle)) {
            lineIndex = index;
            return true;
        }
        ++index;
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

int digitsOnly(const std::string& value) {
    std::string digits;
    for (const unsigned char ch : value) {
        if (ch >= '0' && ch <= '9') {
            digits.push_back(static_cast<char>(ch));
        }
    }
    if (digits.empty()) {
        return -1;
    }
    try {
        const long parsed = std::stol(digits);
        return parsed <= (std::numeric_limits<int>::max)()
            ? static_cast<int>(parsed) : -1;
    } catch (const std::exception&) {
        return -1;
    }
}

bool parseRigLine(const std::string& input, int& id, int& liters, int& max,
    std::string& owner) {
    std::string line = stripColorTags(input);
    if (contains(line, "Бизнес") && contains(line, "Запас")) {
        return false;
    }
    if (contains(line, "Владелец") && !contains(line, "Номер бизнеса")) {
        return false;
    }

    static const std::regex businessPattern(u8"\u041D\u043E\u043C\u0435\u0440 \u0431\u0438\u0437\u043D\u0435\u0441\u0430\\s*:?\\s*(\\d+)",
        std::regex_constants::icase);
    static const std::regex stockPattern("([0-9][0-9.,]*)\\s*/\\s*([0-9][0-9.,]*)");
    std::smatch businessMatch;
    if (!std::regex_search(line, businessMatch, businessPattern)) {
        return false;
    }
    id = digitsOnly(businessMatch[1].str());
    if (id < 0) {
        return false;
    }

    std::smatch stockMatch;
    std::string stockText = line;
    const std::size_t litersPos = line.find(u8"\u043B\u0438\u0442\u0440");
    if (litersPos != std::string::npos) {
        const std::size_t pairPos = line.find('/', litersPos);
        if (pairPos != std::string::npos) {
            const std::size_t start = line.rfind('\t', pairPos);
            const std::size_t end = line.find('\t', pairPos);
            stockText = line.substr(start == std::string::npos ? 0 : start + 1,
                end == std::string::npos ? std::string::npos : end - start - 1);
        }
    }
    if (!std::regex_search(stockText, stockMatch, stockPattern)
        && !std::regex_search(line, stockMatch, stockPattern)) {
        return false;
    }
    liters = digitsOnly(stockMatch[1].str());
    max = digitsOnly(stockMatch[2].str());
    if (liters < 0 || max <= 0) {
        return false;
    }
    liters = (std::min)(liters, max);

    const std::size_t ownerStart = line.find(u8"\u043B\u0438\u0442\u0440\u043E\u0432");
    owner = ownerStart == std::string::npos
        ? std::string() : line.substr(ownerStart + std::strlen(u8"\u043B\u0438\u0442\u0440\u043E\u0432"));
    const std::size_t first = owner.find_first_not_of(" \t:");
    owner = first == std::string::npos ? std::string() : owner.substr(first);
    return true;
}

stLocalPlayer* getLocalPlayer(SFSAMP* samp, bool& apiAvailable) {
    static GetPlayersProc getPlayers = nullptr;
    if (!getPlayers) {
        HMODULE module = GetModuleHandleA("SAMPFUNCS.asi");
        FARPROC address = module ? GetProcAddress(module, getPlayersExport) : nullptr;
        if (address) {
            getPlayers = reinterpret_cast<GetPlayersProc>(address);
        }
    }
    if (!getPlayers || !samp) {
        apiAvailable = false;
        return nullptr;
    }
    apiAvailable = true;
    stPlayerPool* players = getPlayers(samp);
    return players ? players->localPlayerData : nullptr;
}

void requestGpsNow() {
    if (!SF || !rakNet) {
        if (SF) {
            SF->Log("NexaOilBot SF: GPS request failed; RakNet is unavailable.");
        }
        gpsStage = GpsStage::Idle;
        gpsRequestDue = 0;
        return;
    }
    bool playerApiAvailable = false;
    auto* player = getLocalPlayer(SF->getSAMP(), playerApiAvailable);
    HMODULE module = GetModuleHandleA("SAMPFUNCS.asi");
    FARPROC sayAddress = module ? GetProcAddress(module, sayExport) : nullptr;
    if (!playerApiAvailable || !player || !sayAddress) {
        SF->Log("NexaOilBot SF: GPS request failed; native command API is unavailable.");
        gpsStage = GpsStage::Idle;
        gpsRequestDue = 0;
        return;
    }
    // Let SAMPFUNCS route slash commands through SA-MP's native input handler.
    char command[] = "/gps";
    gpsLastRequest = GetTickCount();
    gpsRequestDue = gpsLastRequest + 15000;
    gpsStage = GpsStage::WaitingForCategory;
    reinterpret_cast<SayProc>(sayAddress)(player, command);
    SF->Log("NexaOilBot SF: GPS command submitted through native input.");
}

bool queryDialogActive(SFSAMP* samp, bool& apiAvailable) {
    HMODULE module = GetModuleHandleA("SAMPFUNCS.asi");
    FARPROC address = module ? GetProcAddress(module, getDialogInfoExport) : nullptr;
    if (!address || !samp) {
        apiAvailable = false;
        return false;
    }
    apiAvailable = true;
    auto getDialogInfo = reinterpret_cast<GetDialogInfoProc>(address);
    stDialogInfo* dialog = getDialogInfo(samp);
    return dialog && dialog->isActive != FALSE;
}

bool closeCurrentDialog(SFSAMP* samp, int button, std::uint32_t expectedDialogId) {
    HMODULE module = GetModuleHandleA("SAMPFUNCS.asi");
    FARPROC getDialogAddress = module
        ? GetProcAddress(module, getDialogInfoExport)
        : nullptr;
    FARPROC closeDialogAddress = module
        ? GetProcAddress(module, closeDialogExport)
        : nullptr;
    if (!getDialogAddress || !closeDialogAddress || !samp) {
        return false;
    }

    auto getDialogInfo = reinterpret_cast<GetDialogInfoProc>(getDialogAddress);
    auto closeDialog = reinterpret_cast<CloseDialogProc>(closeDialogAddress);
    stDialogInfo* dialog = getDialogInfo(samp);
    if (!dialog || !dialog->isActive || dialog->dialogID != expectedDialogId) {
        return false;
    }
    closeDialog(dialog, button);
    return true;
}

bool isLocalPlayerSpawned(SFSAMP* samp, bool& apiAvailable) {
    stLocalPlayer* player = getLocalPlayer(samp, apiAvailable);
    return player && player->isActive != FALSE;
}

void handleGpsDialog(const GameEvent& event) {
    if (!SF || !SF->getSAMP()) {
        return;
    }
    auto* samp = SF->getSAMP();
    const DWORD closeUntil = gpsParentCloseUntil.load();
    if (closeUntil != 0) {
        if (static_cast<LONG>(GetTickCount() - closeUntil) >= 0) {
            gpsParentCloseUntil.store(0);
        } else if (event.dialogId == 25309 || contains(event.title, "GPS")
            || contains(event.title, u8"\u041D\u0430\u0432\u0438\u0433\u0430\u0442\u043E\u0440")) {
            gpsParentCloseUntil.store(0);
            char emptyInput[] = "";
            samp->sendDialogResponse(event.dialogId, 0, 0, emptyInput);
            closeCurrentDialog(samp, 0, event.dialogId);
            SF->Log("NexaOilBot SF: dismissed the GPS parent dialog after rig refresh.");
            return;
        }
    }

    if (gpsStage == GpsStage::WaitingForCategory
        && (event.dialogId == 25309 || contains(event.title, "GPS")
            || contains(event.title, u8"\u041D\u0430\u0432\u0438\u0433\u0430\u0442\u043E\u0440")
            || contains(event.text, u8"\u041D\u0435\u0444\u0442\u0435\u0432\u044B\u0448\u043A\u0438 \u0432\u043E\u0434\u043D\u044B\u0435"))) {
        int selectedLine = -1;
        if (findLine(event.text, u8"\u041D\u0435\u0444\u0442\u0435\u0432\u044B\u0448\u043A\u0438 \u0432\u043E\u0434\u043D\u044B\u0435", selectedLine)) {
            gpsStage = GpsStage::WaitingForRigs;
            gpsRequestDue = GetTickCount() + 15000;
            char emptyInput[] = "";
            samp->sendDialogResponse(event.dialogId, 1,
                static_cast<std::uint16_t>(selectedLine), emptyInput);
            SF->Log("NexaOilBot SF: selected water rigs in GPS.");
        } else {
            if (!closeCurrentDialog(samp, 0, event.dialogId)) {
                SF->Log("NexaOilBot SF: could not close unmatched GPS dialog.");
            }
            gpsStage = GpsStage::Idle;
            gpsRequestDue = 0;
            SF->Log("NexaOilBot SF: GPS dialog did not contain the water-rigs option.");
        }
        return;
    }

    if (gpsStage != GpsStage::WaitingForRigs
        || !(event.dialogId == 1727
            || contains(event.text, u8"\u041D\u043E\u043C\u0435\u0440 \u0431\u0438\u0437\u043D\u0435\u0441\u0430")
            || contains(event.title, u8"\u0412\u0441\u0435\u0433\u043E \u0432\u044B\u0448\u0435\u043A"))) {
        return;
    }

    int parsed = 0;
    std::size_t start = 0;
    while (start < event.text.size()) {
        const std::size_t end = event.text.find_first_of("\r\n", start);
        const std::string line = event.text.substr(start,
            end == std::string::npos ? std::string::npos : end - start);
        int id = 0;
        int liters = 0;
        int max = 0;
        std::string owner;
        if (parseRigLine(line, id, liters, max, owner)) {
            menu_pages::UpdateRig(id, liters, max, owner);
            ++parsed;
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
        if (event.text[end] == '\r' && start < event.text.size()
            && event.text[start] == '\n') {
            ++start;
        }
    }
    char emptyInput[] = "";
    samp->sendDialogResponse(event.dialogId, 0, 0, emptyInput);
    closeCurrentDialog(samp, 0, event.dialogId);
    gpsParentCloseUntil.store(GetTickCount() + 5000);
    gpsStage = GpsStage::Idle;
    gpsRequestDue = 0;
    gpsLastSuccess = GetTickCount();
    // Следующее авто-обновление через 30–40 минут (Lua GPS.autoTick).
    gpsNextAuto = gpsLastSuccess + 1800000u + (gpsLastSuccess % 600000u);
    SF->Log("NexaOilBot SF: GPS water-rig data parsed (%d rows); close response sent.", parsed);
}
}

bool game_events::Initialize() {
    if (callbackRegistered) {
        return true;
    }
    if (!SF) {
        return false;
    }
    rakNet = SF->getRakNet();
    if (!rakNet) {
        return false;
    }
    rakNet->registerRakNetCallback(RAKHOOK_TYPE_INCOMING_RPC, &incomingRpcCallback);
    rakNet->registerRakNetCallback(RAKHOOK_TYPE_INCOMING_PACKET, &incomingPacketCallback);
    callbackRegistered = true;
    return true;
}

void game_events::RequestGps() {
    gpsRequestRequested.store(true);
}

void game_events::ProcessPending() {
    std::deque<GameEvent> events;
    bool queueOverflowed = false;
    {
        std::lock_guard<std::mutex> lock(eventMutex);
        events.swap(pendingEvents);
        queueOverflowed = eventQueueOverflowed;
        eventQueueOverflowed = false;
    }

    if (queueOverflowed && SF) {
        SF->Log("NexaOilBot SF: incoming event queue overflowed; some events were dropped.");
    }
    if (serverOverrideRequested.exchange(false)) {
        cycle::OnServerOverride();
    }
    for (const GameEvent& event : events) {
        if (event.type == EventType::ServerMessage) {
            const std::string message = stripColorTags(event.text);
            menu_pages::OnServerMessage(message);
            cycle::OnServerMessage(message);
        } else {
            const std::string title = stripColorTags(event.title);
            const std::string text = stripColorTags(event.text);
            menu_pages::OnDialog(event.dialogId, title, text);
            handleGpsDialog(event);
            cycle::OnDialog(event.dialogId, title, text);
            if (isRelevantDialog(event) && SF) {
                SF->Log("NexaOilBot SF: dialog received (id=%u, style=%u, title=%s).",
                    static_cast<unsigned int>(event.dialogId),
                    static_cast<unsigned int>(event.dialogStyle),
                    event.title.c_str());
            }
        }
    }

    const DWORD now = GetTickCount();
    auto* samp = SF ? SF->getSAMP() : nullptr;
    bool playerStateApiAvailable = false;
    const bool playerSpawned = isLocalPlayerSpawned(samp, playerStateApiAvailable);
    if (playerStateApiAvailable && !playerSpawned) {
        autoGpsRequested = false;
        autoGpsDue = 0;
    } else if (playerSpawned && !autoGpsRequested) {
        autoGpsRequested = true;
        autoGpsDue = now + 1000;
        if (SF) {
            SF->Log("NexaOilBot SF: automatic GPS refresh scheduled after spawn.");
        }
    }
    if (autoGpsDue != 0 && static_cast<LONG>(now - autoGpsDue) >= 0) {
        autoGpsDue = 0;
        gpsRequestRequested.store(true);
    }
    if (gpsStage != GpsStage::Idle && static_cast<LONG>(now - gpsRequestDue) >= 0) {
        gpsStage = GpsStage::Idle;
        gpsRequestDue = 0;
        if (SF) {
            SF->Log("NexaOilBot SF: GPS request timed out.");
        }
    }
    // Периодическое обновление GPS раз в 30–40 минут во время работы цикла.
    if (gpsNextAuto != 0 && static_cast<LONG>(now - gpsNextAuto) >= 0
        && cycle::IsActive()) {
        gpsNextAuto = 0;
        gpsRequestRequested.store(true);
        if (SF) {
            SF->Log("NexaOilBot SF: periodic GPS refresh triggered.");
        }
    }
    if (gpsRequestRequested.exchange(false)) {
        if (gpsStage != GpsStage::Idle && static_cast<LONG>(now - gpsLastRequest) < 15000) {
            if (SF) {
                SF->Log("NexaOilBot SF: GPS request is already in progress.");
            }
        } else {
            gpsStage = GpsStage::Idle;
            gpsRequestDue = now;
        }
    }
    if (gpsStage == GpsStage::Idle && gpsRequestDue != 0
        && static_cast<LONG>(now - gpsRequestDue) >= 0) {
        bool dialogApiAvailable = false;
        const bool dialogActive = queryDialogActive(samp, dialogApiAvailable);
        if (!dialogApiAvailable) {
            gpsRequestDue = 0;
            if (SF) {
                SF->Log("NexaOilBot SF: GPS request failed; dialog API is unavailable.");
            }
        } else if (dialogActive) {
            gpsRequestDue = now + 3000;
        } else {
            requestGpsNow();
        }
    }
}

bool game_events::PlayerFrozen() {
    const DWORD until = frozenUntil.load();
    return until != 0 && static_cast<LONG>(GetTickCount() - until) < 0;
}

bool game_events::UiBlocking() {
    if (!SF || !SF->getSAMP()) {
        return false;
    }
    auto* samp = SF->getSAMP();
    stDialogInfo* dialog = samp->getDialog();
    if (dialog && dialog->isActive) {
        return true;
    }
    stInputInfo* input = samp->getInput();
    return input && input->enabled;
}
