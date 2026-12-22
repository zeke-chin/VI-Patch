/* A partial edit must never widen the slots or start a timer. */
#pragma once
#include <stdio.h>
#include <strings.h>
#include "npcstrip/rotsave.h"

struct rs_config {
    unsigned seen, invalid, enabled, first, last, minutes, seconds, debug;
    unsigned quick, quick_first, quick_last;
};
enum { CFG_TIMER = 1, CFG_SLOTS = 2, CFG_INTERVAL = 4, CFG_DEBUG = 8,
       CFG_QUICK = 16, CFG_QUICK_SLOTS = 32 };

static const struct RS rs_initial = {
    .enabled = RS_TIMER | RS_QUICK, .first = 11 - 1, .last = 15 - 1, .minutes = 5,
    .quick_first = 9 - 1, .quick_last = 10 - 1
};

static void rs_quick_defaults(FILE *f, const struct RS *s) {
    fprintf(f, "Quick save=%u\nQuick save slots=%u-%u\n",
            !!(s->enabled & RS_QUICK), s->quick_first + 1, s->quick_last + 1);
}

static void rs_defaults(FILE *f) {
    fprintf(f, "Rotating saves=%u\nRotating save slots=%u-%u\nRotating save minutes=%u\n"
               "Rotating save debug=%u\n", !!(rs_initial.enabled & RS_TIMER), rs_initial.first + 1,
            rs_initial.last + 1, rs_initial.minutes, rs_initial.debug);
    rs_quick_defaults(f, &rs_initial);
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

static int rs_save_key(const char *key) {
    return !strncasecmp(key, "Rotating save", 13) || !strncasecmp(key, "Quick save", 10);
}

static int rs_config_key(struct rs_config *cfg, const char *key, const char *value) {
    unsigned bit;
    int seconds = 0;
    if (!strcasecmp(key, "Rotating saves")) bit = CFG_TIMER;
    else if (!strcasecmp(key, "Rotating save slots")) bit = CFG_SLOTS;
    else if (!strcasecmp(key, "Rotating save minutes")) bit = CFG_INTERVAL;
    /* Both units use the same bit so a mixed config fails like a duplicate. */
    else if (!strcasecmp(key, "Rotating save seconds")) { bit = CFG_INTERVAL; seconds = 1; }
    else if (!strcasecmp(key, "Rotating save debug")) bit = CFG_DEBUG;
    else if (!strcasecmp(key, "Quick save")) bit = CFG_QUICK;
    else if (!strcasecmp(key, "Quick save slots")) bit = CFG_QUICK_SLOTS;
    else if (rs_save_key(key)) { cfg->invalid = 1; return 1; }
    else return 0;
    if (cfg->seen & bit) cfg->invalid = 1;
    cfg->seen |= bit;
    unsigned a, b;
    if (!rs_number(&value, &a)) cfg->invalid = 1;
    else if (bit == CFG_TIMER || bit == CFG_DEBUG || bit == CFG_QUICK) {
        if (a > 1) cfg->invalid = 1;
        else if (bit == CFG_TIMER) cfg->enabled = a;
        else if (bit == CFG_QUICK) cfg->quick = a;
        else cfg->debug = a;
    } else if (bit == CFG_SLOTS || bit == CFG_QUICK_SLOTS) {
        if (*value != '-') cfg->invalid = 1;
        else {
            ++value;
            if (!rs_number(&value, &b) || a < 1 || a > b || b > 15) cfg->invalid = 1;
            else if (bit == CFG_QUICK_SLOTS) { cfg->quick_first = a - 1; cfg->quick_last = b - 1; }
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
    if (cfg->invalid) return 0;
    if (!cfg->seen) { *out = rs_initial; return 1; }
    const unsigned timer_keys = CFG_TIMER | CFG_SLOTS | CFG_INTERVAL;
    const unsigned quick_keys = CFG_QUICK | CFG_QUICK_SLOTS;
    unsigned timer = cfg->seen & timer_keys, quick = cfg->seen & quick_keys;
    /* Each section may be complete, absent, or just an explicit off switch. */
    if (!timer && !quick) return 0;
    if (timer && timer != timer_keys && (timer != CFG_TIMER || cfg->enabled)) return 0;
    if (quick && quick != quick_keys && (quick != CFG_QUICK || cfg->quick)) return 0;

    struct RS s = rs_initial;
    s.enabled = cfg->enabled ? RS_TIMER : 0;
    if (timer == timer_keys) {
        s.first = cfg->first;
        s.last = cfg->last;
        s.minutes = cfg->minutes;
        s.seconds = cfg->seconds;
    }
    s.debug = cfg->debug;
    if (quick & CFG_QUICK_SLOTS) {
        s.quick_first = cfg->quick_first;
        s.quick_last = cfg->quick_last;
    }
    int overlap = s.first <= s.quick_last && s.quick_first <= s.last;
    /* A legacy opt-out covered both triggers. Keep that choice. Never claim a
     * legacy user's existing timer slots for a newly introduced shortcut. */
    if (cfg->quick || (!quick && cfg->enabled && !overlap)) s.enabled |= RS_QUICK;
    if (s.enabled == (RS_TIMER | RS_QUICK) && overlap) return 0;
    *out = s;
    return 1;
}
