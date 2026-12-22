#define _POSIX_C_SOURCE 200809L
#include "dragon.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char usage[] =
    "Usage: sio-tools [--raw] [--stdin]\n"
    "       sio-tools --rumble left|right [--dry-run]\n"
    "       sio-tools --stop left|right [--dry-run]\n"
    "Read controller changes from the Dragon USB adapter (0e8f:3013).\n"
    "  --raw      Print every input report as eight hex bytes.\n"
    "  --stdin    Read raw reports from standard input instead of USB.\n"
    "  --rumble   Send a 300 ms vibration pulse to one port.\n"
    "  --stop     Stop vibration on one port.\n"
    "  --dry-run  Print the output reports without opening USB.\n";

static void print_state(const uint8_t *data) {
    static const char *const directions[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    static const char *const button_names[] = {
        "Triangle", "Circle", "Cross", "Square",
        "L2", "R2", "L1", "R1",
        "Select", "Start", "L3", "R3",
        "DPadUp", "DPadRight", "DPadDown", "DPadLeft",
    };
    unsigned hat = data[5] & 0xf;
    // The hat and vendor bits bracket a little-endian 16-bit button mask.
    int buttons = (data[5] >> 4) | (data[6] << 4) | ((data[7] & 0xf) << 12);
    printf("id=%u port=%s lx=%u ly=%u rx=%u ry=%u hat=%s buttons=",
           data[0], data[0] == 1 ? "left" : "right", data[3], data[4], data[1], data[2],
           hat < 8 ? directions[hat] : "-");
    if (!buttons) {
        putchar('-');
    }
    const char *separator = "";
    for (size_t i = 0; i < sizeof button_names / sizeof button_names[0]; i++) {
        if (buttons & (1 << i)) {
            printf("%s%s", separator, button_names[i]);
            separator = ",";
        }
    }
    printf(" vendor=0x%x\n", data[7] >> 4);
}

void print_hex(const uint8_t *data, size_t length) {
    for (size_t i = 0; i < length; i++) {
        printf("%02x%c", data[i], i + 1 == length ? '\n' : ' ');
    }
}

bool show_report(struct reader *reader, const uint8_t data[REPORT_SIZE]) {
    if (data[0] != 1 && data[0] != 2) {
        return false;
    }
    if (reader->raw) {
        print_hex(data, REPORT_SIZE);
    } else {
        uint8_t *last = reader->last[data[0] - 1];
        if (memcmp(last, data, REPORT_SIZE) == 0) return true;
        memcpy(last, data, REPORT_SIZE);
        print_state(data);
    }
    if (ferror(stdout)) {
        perror("Cannot write reports");
        exit(EXIT_FAILURE);
    }
    return true;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_line(const char *line, size_t length, uint8_t *data) {
    if (length && line[length - 1] == '\n') length--;
    if (length && line[length - 1] == '\r') length--;
    if (length != REPORT_SIZE * 3 - 1) return false;
    for (int i = 0; i < REPORT_SIZE; i++) {
        int hi = hex_digit(line[3 * i]);
        int lo = hex_digit(line[3 * i + 1]);
        if (hi < 0 || lo < 0 || (i && line[3 * i - 1] != ' ')) return false;
        data[i] = (uint8_t)(hi * 16 + lo);
    }
    return true;
}

static int read_stdin(struct reader *reader) {
    char *line = NULL;
    size_t capacity = 0, number = 0;
    ssize_t length;
    while ((length = getline(&line, &capacity, stdin)) >= 0) {
        uint8_t data[REPORT_SIZE];
        number++;
        if (!parse_line(line, (size_t)length, data) || !show_report(reader, data)) {
            fprintf(stderr, "Invalid report on line %zu. Expected eight hex bytes starting with 01 or 02.\n", number);
            free(line);
            return 1;
        }
    }
    free(line);
    if (ferror(stdin)) {
        perror("Cannot read reports");
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && (!strcmp(argv[1], "--rumble") || !strcmp(argv[1], "--stop"))) {
        bool dry_run = argc == 4 && !strcmp(argv[3], "--dry-run");
        if ((argc != 3 && !dry_run) || (strcmp(argv[2], "left") && strcmp(argv[2], "right"))) {
            fputs(usage, stderr);
            return 2;
        }
        uint8_t port = !strcmp(argv[2], "left") ? 1 : 2;
        return rumble_usb(port, !strcmp(argv[1], "--rumble"), dry_run);
    }

    struct reader reader = {0};
    bool offline = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--raw")) {
            reader.raw = true;
        } else if (!strcmp(argv[i], "--stdin")) {
            offline = true;
        } else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            fputs(usage, stdout);
            return 0;
        } else {
            fputs(usage, stderr);
            return 2;
        }
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    return offline ? read_stdin(&reader) : read_usb(&reader);
}
