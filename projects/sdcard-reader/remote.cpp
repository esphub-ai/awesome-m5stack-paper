#include "remote.h"

#include <cstring>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include <unistd.h>

namespace remote {
namespace {
constexpr char tag[] = "remote";
constexpr uint8_t magic[4] = {'E', 'H', 'P', 'T'};
constexpr uint8_t version = 1;
constexpr uint8_t pending = 0xff, ignored = 0, acted = 1, present = 2, accepted = 3;
constexpr TickType_t duplicateWindow = pdMS_TO_TICKS(3000);

struct Result {
    Command command;
    uint8_t status;
};

struct Seen {
    uint32_t address;
    uint16_t sourcePort, sequence;
    TickType_t at;
    uint8_t status;
    bool used;
};

QueueHandle_t commands, results;
Seen seen[8];
size_t nextSeen;

void answer(int sock, uint32_t address, uint16_t sourcePort, uint16_t sequence, uint8_t status) {
    uint8_t packet[9];
    std::memcpy(packet, magic, sizeof(magic));
    packet[4] = version;
    packet[5] = 'A';
    packet[6] = sequence & 0xff;
    packet[7] = sequence >> 8;
    packet[8] = status;
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = address;
    to.sin_port = htons(sourcePort);
    sendto(sock, packet, sizeof(packet), 0, reinterpret_cast<sockaddr *>(&to), sizeof(to));
}

Seen *find(uint32_t address, uint16_t sourcePort, uint16_t sequence) {
    const TickType_t now = xTaskGetTickCount();
    for (auto &entry : seen) {
        if (entry.used && entry.address == address && entry.sourcePort == sourcePort &&
            entry.sequence == sequence && now - entry.at < duplicateWindow)
            return &entry;
    }
    return nullptr;
}

void listen(void *) {
    int sock = -1;
    for (;;) {
        if (sock < 0) {
            sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            sockaddr_in local{};
            local.sin_family = AF_INET;
            local.sin_addr.s_addr = htonl(INADDR_ANY);
            local.sin_port = htons(port);
            timeval timeout{0, 50000};
            if (sock < 0 || bind(sock, reinterpret_cast<sockaddr *>(&local), sizeof(local)) != 0 ||
                setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0) {
                ESP_LOGW(tag, "UDP listener unavailable, retrying");
                if (sock >= 0) close(sock);
                sock = -1;
                vTaskDelay(pdMS_TO_TICKS(2000));
                continue;
            }
            ESP_LOGI(tag, "Listening for page turns on UDP %u", port);
        }

        // The display task reports results here so this task owns all socket state.
        Result result;
        while (xQueueReceive(results, &result, 0)) {
            const auto &command = result.command;
            if (auto entry = find(command.address, command.sourcePort, command.sequence))
                entry->status = result.status;
            answer(sock, command.address, command.sourcePort, command.sequence, result.status);
        }

        uint8_t packet[16];
        sockaddr_in from{};
        socklen_t length = sizeof(from);
        const int size = recvfrom(sock, packet, sizeof(packet), 0,
                                  reinterpret_cast<sockaddr *>(&from), &length);
        if (size < 8 || std::memcmp(packet, magic, sizeof(magic)) || packet[4] != version) continue;
        const uint8_t kind = packet[5];
        const uint16_t sequence = packet[6] | (packet[7] << 8);
        const uint32_t address = from.sin_addr.s_addr;
        const uint16_t sourcePort = ntohs(from.sin_port);
        const auto *ip = reinterpret_cast<const uint8_t *>(&address);
        if (kind == 'H') {
            ESP_LOGI(tag, "Hello from %u.%u.%u.%u:%u", ip[0], ip[1], ip[2], ip[3], sourcePort);
            answer(sock, address, sourcePort, sequence, present);
            continue;
        }
        if (kind != 'N' && kind != 'P') continue;
        // Remotes retransmit until answered. Repeat the stored answer for duplicates.
        if (auto entry = find(address, sourcePort, sequence)) {
            answer(sock, address, sourcePort, sequence,
                   entry->status == pending ? accepted : entry->status);
            continue;
        }
        const Command command{kind == 'N', sequence, address, sourcePort};
        if (xQueueSend(commands, &command, 0) != pdTRUE) {
            answer(sock, address, sourcePort, sequence, ignored);
            continue;
        }
        seen[nextSeen] = {address, sourcePort, sequence, xTaskGetTickCount(), pending, true};
        nextSeen = (nextSeen + 1) % (sizeof(seen) / sizeof(seen[0]));
        // Tell the remote at once so a slow turn is not mistaken for a lost packet.
        answer(sock, address, sourcePort, sequence, accepted);
        ESP_LOGI(tag, "%s page from %u.%u.%u.%u seq=%u", command.forward ? "Next" : "Previous",
                 ip[0], ip[1], ip[2], ip[3], sequence);
    }
}
}

void begin() {
    commands = xQueueCreate(8, sizeof(Command));
    results = xQueueCreate(8, sizeof(Result));
    xTaskCreate(listen, "page_remote", 4096, nullptr, 5, nullptr);
}

bool receive(Command &command) {
    return commands && xQueueReceive(commands, &command, 0) == pdTRUE;
}

void reply(const Command &command, bool done) {
    const Result result{command, static_cast<uint8_t>(done ? acted : ignored)};
    xQueueSend(results, &result, 0);
}
}
