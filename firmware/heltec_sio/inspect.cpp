#include "inspect.h"

#include <stdio.h>
#include <string.h>

namespace sio {

static const char *label(Status status) {
    switch (status) {
        case Status::NoPad:       return "NO PAD";
        case Status::AckTimeout:  return "ACK TIMEOUT";
        case Status::BadHeader:   return "BAD HEADER";
        case Status::Unsupported: return "UNSUPPORTED";
        case Status::Digital:     return "DIGITAL";
        case Status::Analog:      return "ANALOG";
        case Status::SpiError:    return "SPI ERROR";
    }
    return "UNKNOWN";
}

using Hex = char[2 * sizeof(Report::bytes) + 1];

static void hexReply(const Report &r, Hex &hex) {
    static const char digits[] = "0123456789ABCDEF";
    for (unsigned i = 0; i < r.size; ++i) {
        hex[2 * i] = digits[r.bytes[i] >> 4];
        hex[2 * i + 1] = digits[r.bytes[i] & 15];
    }
    hex[2 * r.size] = '\0';
}

void describe(const Report &r, Line &line) {
    static const char *const names[] = {
        "Select", "L3", "R3", "Start", "DPadUp", "DPadRight", "DPadDown", "DPadLeft",
        "L2", "R2", "L1", "R1", "Triangle", "Circle", "Cross", "Square",
    };
    Hex raw;
    hexReply(r, raw);
    if (!r.connected()) {
        if (r.status == Status::AckTimeout) {
            snprintf(line, sizeof line, "ACK TIMEOUT byte=%u raw=%s", r.size, raw);
        } else {
            snprintf(line, sizeof line, "%s raw=%s", label(r.status), r.size ? raw : "-");
        }
        return;
    }

    char keys[96] = "-";
    size_t used = 0;
    for (unsigned bit = 0; bit < 16 && used < sizeof keys; ++bit) {
        if (r.buttons() & (1u << bit)) {
            used += size_t(snprintf(keys + used, sizeof keys - used, "%s%s", used ? "," : "", names[bit]));
        }
    }
    char sticks[32] = {};
    if (r.status == Status::Analog) {
        snprintf(sticks, sizeof sticks, " lx=%u ly=%u rx=%u ry=%u", r.bytes[7], r.bytes[8], r.bytes[5], r.bytes[6]);
    }
    snprintf(line, sizeof line, "%s buttons=%s%s raw=%s", label(r.status), keys, sticks, raw);
}

// Five vertical columns per glyph, with the top pixel in the low bit.
static const uint8_t *glyph(char c) {
    static const uint8_t font[][5] = {
        {62,81,73,69,62}, {0,66,127,64,0}, {98,81,73,73,70}, {34,65,73,73,54}, // 0-3
        {24,20,18,127,16}, {39,69,69,69,57}, {62,73,73,73,48}, {1,113,9,5,3}, // 4-7
        {54,73,73,73,54}, {6,73,73,73,62}, // 8-9
        {126,9,9,9,126}, {127,73,73,73,54}, {62,65,65,65,34}, {127,65,65,65,62}, // A-D
        {127,73,73,73,65}, {127,9,9,9,1}, {62,65,73,73,58}, {127,8,8,8,127}, // E-H
        {0,65,127,65,0}, {32,64,65,63,1}, {127,8,20,34,65}, {127,64,64,64,64}, // I-L
        {127,2,12,2,127}, {127,4,8,16,127}, {62,65,65,65,62}, {127,9,9,9,6}, // M-P
        {62,65,81,33,94}, {127,9,25,41,70}, {38,73,73,73,50}, {1,1,127,1,1}, // Q-T
        {63,64,64,64,63}, {31,32,64,32,31}, {127,32,24,32,127}, {99,20,8,20,99}, // U-X
        {3,4,120,4,3}, {97,81,73,69,67}, // Y-Z
        {0,0,0,0,0},
    };
    if (c >= '0' && c <= '9') return font[c - '0'];
    if (c >= 'A' && c <= 'Z') return font[10 + c - 'A'];
    return font[36];
}

static void text(Screen &screen, int x, int y, const char *s) {
    for (; *s && x + 5 <= 128; ++s, x += 6) {
        const uint8_t *columns = glyph(*s);
        for (int i = 0; i < 5; ++i) {
            int bits = columns[i] << (y % 8);
            screen[y / 8][x + i] |= uint8_t(bits);
            if (y / 8 < 7) screen[y / 8 + 1][x + i] |= uint8_t(bits >> 8);
        }
    }
}

static void controls(Screen &screen, uint16_t buttons) {
    static const struct { const char *name; int bit; } cells[] = {
        {"UP", 4},    {"TRI", 12},   {"L1", 10}, {"R1", 11},
        {"RIGHT", 5}, {"CIR", 13},   {"L2", 8},  {"R2", 9},
        {"DOWN", 6},  {"CROSS", 14}, {"L3", 1},  {"R3", 2},
        {"LEFT", 7},  {"SQR", 15},   {"SEL", 0}, {"START", 3},
    };
    for (int i = 0; i < 16; ++i) {
        int x = (i % 4) * 32, y = 10 + (i / 4) * 9;
        text(screen, x + 16 - 3 * int(strlen(cells[i].name)), y, cells[i].name);
        if (buttons & (1u << cells[i].bit)) {
            for (int row = y - 1; row <= y + 6; ++row) {
                for (int col = x; col < x + 31; ++col) screen[row / 8][col] ^= uint8_t(1 << (row % 8));
            }
        }
    }
}

void render(const Report &r, Screen &screen, bool heartbeat) {
    memset(screen, 0, sizeof screen);
    Hex raw;
    hexReply(r, raw);
    text(screen, 2, 1, label(r.status));
    char line[22];
    if (r.size >= 2) {
        snprintf(line, sizeof line, "ID %02X", r.bytes[1]);
        text(screen, 83, 1, line);
    }
    for (auto &column : screen[0]) column ^= 0xff;
    memset(screen[1], 1, sizeof screen[1]);
    if (heartbeat) memset(screen[0] + 121, 0xc3, 4);

    if (!r.connected()) {
        switch (r.status) {
            case Status::NoPad:      text(screen, 2, 24, "WAITING FOR ACK"); break;
            case Status::AckTimeout:
                snprintf(line, sizeof line, "NO ACK AT BYTE %u", r.size);
                text(screen, 2, 24, line);
                break;
            case Status::BadHeader:  text(screen, 2, 24, "CHECK DATA AND CLOCK"); break;
            case Status::Unsupported: text(screen, 2, 24, "UNKNOWN PAD ID"); break;
            case Status::SpiError:   text(screen, 2, 24, "SPI INIT FAILED"); break;
            default: break;
        }
        if (r.size) {
            text(screen, 2, 48, "RX");
            text(screen, 20, 48, raw);
        }
        return;
    }

    controls(screen, r.buttons());
    if (r.status == Status::Analog) {
        snprintf(line, sizeof line, "L%3u %3u    R%3u %3u", r.bytes[7], r.bytes[8], r.bytes[5], r.bytes[6]);
        text(screen, 4, 47, line);
        snprintf(line, sizeof line, "%.6s %.4s %.8s", raw, raw + 6, raw + 10);
    } else {
        snprintf(line, sizeof line, "RX %.6s %.4s", raw, raw + 6);
    }
    text(screen, 4, 56, line);
}

} // namespace sio
