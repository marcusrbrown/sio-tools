#ifndef DRAGON_H
#define DRAGON_H

#include <stdbool.h>
#include <stdint.h>

enum { REPORT_SIZE = 8 };

struct reader {
    bool raw;
    uint8_t last[2][REPORT_SIZE];
};

bool show_report(struct reader *reader, const uint8_t data[REPORT_SIZE]);
int read_usb(struct reader *reader);

#endif
