#include "plugin.h"
#include <fstream> // Добавьте этот заголовочный файл для работы с файлами

using namespace std::placeholders;

bool afk = false;
char time_value = -1;
char weather_value = -1;

#define PREFIX "{c43d5c}<3 "

kthook::kthook_signal<prototype::init_game_instance_t> hook_game_instance { 0x745560 };

c_plugin::c_plugin() : inited(false) {
    update_hook.set_cb(std::bind(&c_plugin::update, this, _1));
    update_hook.install();

    // Отправка сообщения в чат при запуске скрипта
    if (c_chat::get()->ref() != nullptr) {
        c_chat::get()->ref()->add_message(-1, "Script loaded");
    }
}

HWND game_window_handle = []() {
    HWND* window_handle = *reinterpret_cast<HWND**>(0xC17054);
    if (window_handle != nullptr)
        return *window_handle;

    hook_game_instance.after += [](const auto& hook, HWND& return_hwnd, HINSTANCE instance) { game_window_handle = return_hwnd; };

    return HWND(0);
}();

bool c_plugin::on_receive_rpc(unsigned char& _id, RakNet::BitStream* bs) {
    if (_id == 252) {
        std::vector<uint8_t> bytes{ };
        for (int i = 0; i < bs->GetNumberOfBytesUsed(); i++) {
            uint8_t b;
            bs->Read(b);
            bytes.push_back(b);
        }
        std::string packet_data(bytes.begin(), bytes.end());
        c_chat::get()->ref()->add_message(-1, packet_data.c_str());

        // Запись данных в файл
        std::ofstream file("packet_data.txt", std::ios::app); // Открываем файл для добавления данных
        if (file.is_open()) {
            file << packet_data << std::endl;
            file.close();
        }
    }
    return true;
}

bool c_plugin::on_send_packet(RakNet::BitStream* bs, PacketPriority& priority, PacketReliability& reliability, char& ord_channel) {
    bs->ResetReadPointer();
    uint8_t _id;
    bs->Read(_id);
    if (_id == 252) {
        std::vector<uint8_t> bytes{ };
        for (int i = 0; i < bs->GetNumberOfBytesUsed(); i++) {
            uint8_t b;
            bs->Read(b);
            bytes.push_back(b);
        }
        std::string packet_data(bytes.begin(), bytes.end());
        c_chat::get()->ref()->add_message(-1, packet_data.c_str());

        // Запись данных в файл
        std::ofstream file("packet_data.txt", std::ios::app); // Открываем файл для добавления данных
        if (file.is_open()) {
            file << packet_data << std::endl;
            file.close();
        }
    }
    return true;
}

void c_plugin::update(const decltype(update_hook)& hook) {
    if (!inited && c_chat::get()->ref() != nullptr && rakhook::initialize()) {
        rakhook::on_receive_rpc += std::bind(&c_plugin::on_receive_rpc, this, _1, _2);
        rakhook::on_send_packet += std::bind(&c_plugin::on_send_packet, this, _1, _2, _3, _4);
        inited = true;
    }
    return hook.get_trampoline()();
}

c_plugin::~c_plugin() {
    update_hook.remove();
    hook_game_instance.remove();
    rakhook::destroy();
}

#undef PREFIX