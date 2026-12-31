#include "plugin.h"

#include "game_events.h"
#include "flight.h"
#include "cycle.h"
#include "menu.h"
#include "menu_pages.h"
#include "routes.h"

#include <cstdlib>
#include <exception>
#include <string>
#include <vector>

std::unique_ptr<SAMPFUNCS> SF;

namespace {
HMODULE pluginModule = nullptr;
bool commandRegistered = false;
bool presentRegistered = false;
bool windowCallbackRegistered = false;
using GetMiscInfoProc = stMiscInfo* (__thiscall *)(SFSAMP*);
constexpr const char* getMiscInfoExport = "?getMisc@SFSAMP@@QAEPAUMiscInfo@@XZ";

void __stdcall toggleMenu(std::string) {
    menu::Toggle();
}

void __stdcall toggleLicense(std::string) {
    menu::ToggleLicense();
}

void __stdcall selectTab(std::string params) {
    menu::SelectTab(params);
}

void __stdcall loadRoute(std::string params) {
    if (params == "stop") {
        if (flight::IsActive()) {
            flight::Stop("route playback stopped by command.");
        } else {
            SF->Log("NexaOilBot SF: no route playback is active.");
        }
        return;
    }

    char* end = nullptr;
    const long id = std::strtol(params.c_str(), &end, 10);
    if (end == params.c_str() || id < 1 || id > 1000) {
        SF->Log("NexaOilBot SF: use /oilroute 242-248 [play|reverse-play|reverse|vehicle] or /oilroute stop.");
        return;
    }
    std::string option(end);
    const std::size_t firstOptionChar = option.find_first_not_of(" \t\r\n");
    if (firstOptionChar == std::string::npos) {
        option.clear();
    } else {
        const std::size_t lastOptionChar = option.find_last_not_of(" \t\r\n");
        option = option.substr(firstOptionChar, lastOptionChar - firstOptionChar + 1);
    }
    if (!option.empty() && option != "reverse" && option != "vehicle"
        && option != "play" && option != "reverse-play") {
        SF->Log("NexaOilBot SF: use /oilroute 242-248 [play|reverse-play|reverse|vehicle] or /oilroute stop.");
        return;
    }

    std::vector<routes::Frame> frames;
    std::string error;
    if (!routes::Load(static_cast<int>(id), frames, error)) {
        SF->Log("NexaOilBot SF: route %ld: %s.", id, error.c_str());
        return;
    }
    if (option == "reverse") {
        std::vector<routes::Frame> reversed;
        if (!routes::Reverse(frames, reversed, error)) {
            SF->Log("NexaOilBot SF: route %ld reverse: %s.", id, error.c_str());
            return;
        }
        if (option == "play" || option == "reverse-play") {
            if (!flight::Start(frames, option == "reverse-play", error)) {
                SF->Log("NexaOilBot SF: route %ld playback failed: %s.", id, error.c_str());
                return;
            }
            SF->Log("NexaOilBot SF: route %ld playback started (%s, %u frames).",
                id, option == "reverse-play" ? "reverse" : "forward",
                static_cast<unsigned int>(frames.size()));
            return;
        }
        const routes::Frame& start = reversed.front();
        SF->Log("NexaOilBot SF: route %ld reverse data ready (%u frames; start %.1f, %.1f, %.1f).",
            id, static_cast<unsigned int>(reversed.size()), start.x, start.y, start.z);
        return;
    }
    if (option == "vehicle") {
        auto* samp = SF->getSAMP();
        HMODULE sampfuncsModule = GetModuleHandleA("SAMPFUNCS.asi");
        FARPROC getMiscAddress = sampfuncsModule
            ? GetProcAddress(sampfuncsModule, getMiscInfoExport)
            : nullptr;
        if (!samp || !getMiscAddress) {
            SF->Log("NexaOilBot SF: vehicle inspection API is unavailable in this SAMPFUNCS runtime.");
            return;
        }
        auto getMiscInfo = reinterpret_cast<GetMiscInfoProc>(getMiscAddress);
        auto* misc = getMiscInfo(samp);
        auto* playerPed = misc ? misc->localPlayerPed : nullptr;
        actor_info* actor = playerPed ? playerPed->gtaPed : nullptr;
        vehicle_info* vehicle = actor ? actor->vehicle : nullptr;
        if (!vehicle) {
            SF->Log("NexaOilBot SF: route %ld loaded; local player is not in a vehicle.", id);
            return;
        }
        SF->Log("NexaOilBot SF: route %ld loaded; vehicle position %.1f, %.1f, %.1f; route start %.1f, %.1f, %.1f.",
            id,
            vehicle->base.coords[0], vehicle->base.coords[1], vehicle->base.coords[2],
            frames.front().x, frames.front().y, frames.front().z);
        return;
    }
    SF->Log("NexaOilBot SF: route %ld decrypted and parsed (%u frames).",
        id, static_cast<unsigned int>(frames.size()));
}

bool CALLBACK presentCallback(
    CONST RECT* sourceRect,
    CONST RECT* destRect,
    HWND destWindowOverride,
    CONST RGNDATA* dirtyRegion
) {
    (void)sourceRect;
    (void)destRect;
    (void)destWindowOverride;
    (void)dirtyRegion;

    if (!SF) {
        return true;
    }

    auto* render = SF->getRender();
    if (render && SUCCEEDED(render->BeginRender())) {
        // Исключение не должно выйти из колбэка в MSVC-код: SJLJ-исключения
        // не разворачиваются через кадры SAMPFUNCS.asi/gta_sa.exe → terminate.
        try {
            menu::Draw(render);
        } catch (const std::exception& e) {
            SF->Log("[NexaOilBot] render exception: %s", e.what());
        } catch (...) {
            SF->Log("[NexaOilBot] render unknown exception");
        }
        render->EndRender();
    }
    return true;
}

bool CALLBACK resetCallback(
    IDirect3DDevice9* device,
    D3DPRESENT_PARAMETERS* parameters
) {
    return menu::OnReset(device, parameters);
}

bool __stdcall windowProcCallback(
    HWND hwnd,
    UINT message,
    WPARAM wParam,
    LPARAM lParam
) {
    return menu::WndProc(hwnd, message, wParam, lParam);
}

// Тело mainloop вынесено в отдельную функцию, чтобы исключение не пересекало
// границу плагина: mainloop вызывается из MSVC-кода, а SJLJ-исключения не
// разворачиваются через кадры SAMPFUNCS.asi/gta_sa.exe → terminate → abort().
void mainloopImpl(SFSAMP* samp) {
    if (game_events::Initialize()) {
        game_events::ProcessPending();
    }
    menu::ProcessPendingInputCleanup();
    flight::Tick();
    cycle::Tick();
    menu_pages::PollHotkey();

    static bool inputApiChecked = false;
    if (!inputApiChecked) {
        inputApiChecked = true;
        HMODULE sfModule = GetModuleHandleA("SAMPFUNCS.asi");
        const bool pads = sfModule
            && GetProcAddress(sfModule, "?emulateGTAKey@SFGame@@QAEXHH@Z") != nullptr;
        const bool chat = sfModule
            && GetProcAddress(sfModule, "?getInput@SFSAMP@@QAEPAUInputInfo@@XZ") != nullptr;
        const bool dialog = sfModule
            && GetProcAddress(sfModule, "?getDialog@SFSAMP@@QAEPAUDialogInfo@@XZ") != nullptr;
        SF->Log("NexaOilBot SF: input API pads=%d chat=%d dialog=%d.",
            pads ? 1 : 0, chat ? 1 : 0, dialog ? 1 : 0);
    }

    if (!commandRegistered) {
        if (!samp->registerChatCommand("oilh", &toggleMenu)) {
            SF->Log("NexaOilBot SF: failed to register /oilh.");
            return;
        }

        commandRegistered = true;
        if (!samp->registerChatCommand("oillic", &toggleLicense)) {
            SF->Log("NexaOilBot SF: failed to register /oillic.");
        }
        if (!samp->registerChatCommand("oiltab", &selectTab)) {
            SF->Log("NexaOilBot SF: failed to register /oiltab.");
        }
        if (!samp->registerChatCommand("oilroute", &loadRoute)) {
            SF->Log("NexaOilBot SF: failed to register /oilroute.");
        }
        SF->Log("NexaOilBot SF v" NEXAOILBOT_VERSION " loaded. Use /oilh to toggle the menu.");
    }

    if (!windowCallbackRegistered) {
        auto* game = SF->getGame();
        if (!game) {
            SF->Log("NexaOilBot SF: game input handler is unavailable.");
            return;
        }
        game->registerWndProcCallback(SFGame::HIGH_CB_PRIORITY, &windowProcCallback);
        windowCallbackRegistered = true;
    }

    if (!presentRegistered) {
        auto* render = SF->getRender();
        if (!render) {
            SF->Log("NexaOilBot SF: renderer is unavailable.");
            return;
        }

        render->registerD3DCallback(D3DMETHOD_PRESENT, reinterpret_cast<void*>(&presentCallback));
        render->registerD3DCallback(D3DMETHOD_RESET, reinterpret_cast<void*>(&resetCallback));
        presentRegistered = true;
    }
}

void CALLBACK mainloop() {
    if (!SF) {
        return;
    }

    auto* samp = SF->getSAMP();
    if (!samp || !samp->IsInitialized()) {
        return;
    }

    try {
        mainloopImpl(samp);
    } catch (const std::exception& e) {
        SF->Log("[NexaOilBot] mainloop exception: %s", e.what());
    } catch (...) {
        SF->Log("[NexaOilBot] mainloop unknown exception");
    }
}
}

bool ResolvePluginPath(const std::wstring& relativePath, std::wstring& path) {
    if (!pluginModule) {
        return false;
    }
    std::vector<wchar_t> modulePath(32768);
    const DWORD length = GetModuleFileNameW(pluginModule, modulePath.data(),
        static_cast<DWORD>(modulePath.size()));
    if (length == 0 || length >= modulePath.size()) {
        return false;
    }
    std::wstring root(modulePath.data(), length);
    const std::size_t separator = root.find_last_of(L"\\/");
    if (separator == std::wstring::npos) {
        return false;
    }
    root.resize(separator + 1);
    path = root + relativePath;
    return true;
}

std::string NarrowPath(const std::wstring& path) {
    if (path.empty()) {
        return std::string();
    }
    const int required = WideCharToMultiByte(CP_ACP, 0, path.c_str(),
        static_cast<int>(path.size()), nullptr, 0, nullptr, nullptr);
    if (required <= 0) {
        return std::string();
    }
    std::string result(static_cast<std::size_t>(required), '\0');
    WideCharToMultiByte(CP_ACP, 0, path.c_str(),
        static_cast<int>(path.size()), result.data(), required, nullptr, nullptr);
    return result;
}

bool PluginInit(HMODULE module) {
    pluginModule = module;
    SF = std::make_unique<SAMPFUNCS>();
    std::string routeError;
    const bool routesInitialized = routes::Initialize(module, routeError);
    if (!SF->initPlugin(&mainloop, module)) {
        SF.reset();
        return false;
    }
    if (!routesInitialized) {
        SF->Log("NexaOilBot SF: route loader initialization failed: %s.", routeError.c_str());
    }
    return true;
}
