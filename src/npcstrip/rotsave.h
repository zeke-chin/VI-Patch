/* Payload/game ABI. All slots here are zero based. Keep the prefix stable across live updates. */
#pragma once
#define RS_STATE 0xE814000u
struct RS {
    unsigned enabled, stage, first, last, minutes, slot;
    unsigned completed, persisted;
    unsigned generation, index, metadata, held, warned, observed, started;
    unsigned long long op, rate, due, deadline, debounce;
    unsigned checking, verified, delayed, paused;
    unsigned seconds;  /* alternative to minutes, zero in older builds */
    unsigned debug;    /* payload only, does not affect the save timer */
};
_Static_assert(sizeof(struct RS) <= 0x100, "RS_STATE reservation");

static inline unsigned rs_interval_seconds(const struct RS *s) {
    return s->seconds ? s->seconds : s->minutes * 60;
}

enum { RS_QUEUED = 100, RS_STARTED, RS_WRITE, RS_SAVED, RS_OFF, RS_BUSY,
       RS_UNSAFE, RS_REJECTED, RS_LOST, RS_TIMEOUT, RS_FAILED, RS_UNCONFIRMED,
       RS_VERIFY, RS_NO_VERIFY, RS_QUEUE_DELAY, RS_WRITE_DELAY, RS_PAUSED };
