/* Collect the three keys first. A partial edit must never widen the slots or
 * turn hotkey-only mode into a timed overwrite on a later config reload. */
#pragma once
#include <stdio.h>
#include <strings.h>
#include "npcstrip/rotsave.h"

struct rs_config {
    unsigned seen, invalid, enabled, first, last, minutes, seconds;
};

static void rs_defaults(FILE *f) {
    fputs("Rotating saves=0\nRotating save slots=11-15\nRotating save minutes=5\n", f);
}

static const char *rs_space(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    return p;
}

/* Strict unsigned decimal, bounded by one day in seconds. */
static int rs_number(const char **value, unsigned *n) {
    const char *p = rs_space(*value);
    if (*p < '0' || *p > '9') return 0;
    unsigned v = 0;
    do {
        v = v * 10 + (*p++ - '0');
        if (v > 86400) return 0;
    } while (*p >= '0' && *p <= '9');
    *n = v;
    *value = rs_space(p);
    return 1;
}

static int rs_config_key(struct rs_config *cfg, const char *key, const char *value) {
    unsigned bit;
    int seconds = 0;
    if (!strcasecmp(key, "Rotating saves")) bit = 1;
    else if (!strcasecmp(key, "Rotating save slots")) bit = 2;
    else if (!strcasecmp(key, "Rotating save minutes")) bit = 4;
    /* Both units use the same bit so a mixed config fails like a duplicate. */
    else if (!strcasecmp(key, "Rotating save seconds")) { bit = 4; seconds = 1; }
    else return 0;
    if (cfg->seen & bit) cfg->invalid = 1;
    cfg->seen |= bit;
    unsigned a, b;
    if (!rs_number(&value, &a)) cfg->invalid = 1;
    else if (bit == 1) {
        if (a > 1) cfg->invalid = 1;
        else cfg->enabled = a;
    } else if (bit == 2) {
        if (*value != '-') cfg->invalid = 1;
        else {
            ++value;
            if (!rs_number(&value, &b) || a < 1 || a > b || b > 15) cfg->invalid = 1;
            else { cfg->first = a - 1; cfg->last = b - 1; }
        }
    } else if (seconds) {
        if (a < 5) cfg->invalid = 1;
        else cfg->seconds = a;
    } else if (a > 1440) cfg->invalid = 1;
    else cfg->minutes = a;
    if (*value) cfg->invalid = 1;
    return 1;
}

static int rs_config_apply(const struct rs_config *cfg, struct RS *out) {
    *out = (struct RS){0};
    if (cfg->invalid || (cfg->seen && cfg->seen != 7)) return 0;
    out->enabled = cfg->enabled;
    out->first = cfg->first;
    out->last = cfg->last;
    out->minutes = cfg->minutes;
    out->seconds = cfg->seconds;
    return 1;
}
