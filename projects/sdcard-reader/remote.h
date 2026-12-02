#pragma once

#include <cstdint>

// LAN page turns from a paired remote such as Chain DualKey. A remote broadcasts
// an 8-byte UDP packet to port 47391:
//   "EHPT", version 1, command ('N' next, 'P' previous, 'H' hello), sequence (LE16)
// The reader answers the sender with the same header, command 'A' and one status
// byte: 1 acted, 0 nothing to turn, 2 hello reply, 3 accepted. A page command is
// answered 3 as soon as it is queued and 1 or 0 once the turn has finished, which
// can take seconds when earlier pages are rebuilt. Remotes retransmit until answered.
namespace remote {
constexpr uint16_t port = 47391;

struct Command {
    bool forward;
    uint16_t sequence;
    uint32_t address;
    uint16_t sourcePort;
};

// Start the UDP listener task. Safe to call before Wi-Fi connects.
void begin();
// Fetch the next page-turn command without blocking.
bool receive(Command &command);
// Report the result of a received command back to its remote.
void reply(const Command &command, bool acted);
}
