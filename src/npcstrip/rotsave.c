/* Story saves, PPSA38500 01.002.001. Only the script tick produces NS events.
 * The executor runs under the game's queue lock and never calls a native. */
#include "rotsave.h"
typedef unsigned char u8;
typedef unsigned u32;
typedef unsigned long long u64;

#pragma GCC visibility push(hidden)
extern u8 IMAGE[], G_SCRIPTLOCK[];
extern void G_LOCK(void *), G_UNLOCK(void *), ev(u32, u32, u32);
extern struct RS RS_S;
#pragma GCC visibility pop
#define G8(a)  (*(volatile u8  *)(IMAGE + (a)))
#define G32(a) (*(volatile u32 *)(IMAGE + (a)))
#define G64(a) (*(volatile u64 *)(IMAGE + (a)))
#define MODE G32(0xC359740)
#define STEP G32(0xC05D778)
#define SLOT G32(0xA921EA8)
#define AUTO G8(0xC05D77C)
#define RESULT G32(0xA921EAC)
#define TASK G32(0xE061948)
#define HEAD G32(0xC05D764)
#define TAIL G32(0xC05D760)
#define COUNT G32(0xC05D768)
#define RING(i) G64(0xC05D6A0 + 8 * (i))
struct Op { u64 vt; u32 status, type, phase, meta, result; };
#define OP ((volatile struct Op *)G64(0xC042F20))

/* The executor can consume only an armed generation, exactly once. */
enum { IDLE, CLAIMED, RUNNING, EXPIRED, ARMED };
enum { CHECK_NONE, CHECK_TIMER, CHECK_HOTKEY };
static u32 stage(void) { return __atomic_load_n(&RS_S.stage, __ATOMIC_ACQUIRE); }
static void publish(u32 v) { __atomic_store_n(&RS_S.stage, v, __ATOMIC_RELEASE); }
static int claim(u32 from) {
    return __atomic_compare_exchange_n(&RS_S.stage, &from, CLAIMED, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}
static u32 target(const struct RS *s) { return s->quick ? s->quick_slot : s->slot; }
static int valid(const struct RS *s) {
    u32 first = s->quick ? s->quick_first : s->first;
    u32 last = s->quick ? s->quick_last : s->last;
    return first <= target(s) && target(s) <= last && last < 15;
}
static u32 event_target(const struct RS *s) {
    return target(s) | (s->quick ? RS_QUICK_EVENT : 0);
}
static void report(const struct RS *s, u32 code) {
    ev(code, event_target(s), s->generation);
}

#ifndef RS_TEST
static u64 ticks(void) { return __builtin_ia32_rdtsc(); }
/* The displaced lea is seven bytes. Both continuations expect the original
 * call-site stack alignment. The two trailing bytes stay untouched. */
__asm__(
    ".section .text.entry,\"ax\"\n"
    ".globl rs_entry\n"
    "rs_entry:\n"
    "    mov %rbx, %rdi\n"
    "    mov %r14d, %esi\n"
    "    call rs_redirect\n"
    "    test %eax, %eax\n"
    "    jnz SAVE_NEXT\n"
    "    lea SAVE_NAME(%rip), %rdi\n"
    "    jmp SAVE_AUTO\n"
    ".previous\n");

static void title(u32 n) {
    typedef int (*Format)(void *, u32, const void *, ...);
    ((Format)(IMAGE + 0x8D9A60))(IMAGE + 0xC045230, 0x16, IMAGE + 0x9C5777D, IMAGE + 0x9E1F920, n);
    ((void (*)(u32))(IMAGE + 0x6572CB0))(n);
}
#endif

int rs_redirect(volatile struct Op *op, u32 meta) {
    struct RS *s = &RS_S;
    u32 token = stage();
    if (token < ARMED || op != OP || !claim(token)) return 0;
    /* The record is a singleton. Also bind to the exact ring position that
     * advanced on our enqueue, not merely to the pointer or the operation type. */
    if (token != s->generation || (u64)op != s->op || !COUNT || HEAD != s->index ||
        RING((s->index + 1) % 24) != s->op || op->status != 1 || op->phase != 9 ||
        meta != s->metadata) {
        publish(token);
        return 0;
    }
    /* A late request still belongs to us. Take the game's skip path, as when
     * saving is blocked. Falling through here would overwrite the autosave. */
    if (ticks() >= s->deadline || !valid(s) || MODE || STEP) {
        publish(EXPIRED);
        return 1;
    }

    /* Nonnegative slot path at 0x535B318. Let the executor run phase 10. */
    u32 n = target(s);
    G32(0xC05D780) = meta;
    G32(0xC05D7B4) = 0;
    G32(0xC05D7B8) = 0;
    G8(0xC31E7A0) = 0;
    G8(0xC045230) = 0;
    AUTO = 0;
    SLOT = n;
    MODE = 5;
    title(n);
    G32(0xA921E68) = SLOT;
    STEP = 1;
    publish(RUNNING);
    return 1;
}

#ifndef RS_TEST
struct Context { u64 *args, *ret; int argc; u32 reserved; };
static u32 native(u32 rva, int count, u64 *args, u64 *ret) {
    struct Context ctx = {args, ret, count, 0};
    ((void (*)(struct Context *))(IMAGE + rva))(&ctx);
    return (u32)ret[0];
}
#endif
static u32 query(u32 rva, int count) {
    u64 args[2] = {0}, ret[2] = {0};
    return native(rva, count, args, ret);
}

static int ready(void) {
    volatile struct Op *op = OP;
    if (STEP || MODE || TASK || COUNT || !op || op->status == 1 || op->type != 14 ||
        op->vt != (u64)(IMAGE + 0xA1BDFE0) || G8(0xC043071) || G8(0xC342D72) ||
        query(0x6CC6210, 0)) return RS_BUSY;                 /* story autosave in progress */
    if (query(0x6B0FF40, 0) || !G64(0xDCDBCB0) || query(0x6C7C320, 1)) return RS_UNSAFE;
    /* Player id is always 0 (0x6C7C550). FADED_IN reads no arguments in this build. */
    if (!query(0x6C7C9A0, 1) || query(0x6CD5770, 0) || !query(0x6B19920, 0)) return RS_UNSAFE;
    u64 args[2] = {0}, ped[4] = {0}, ret[2] = {0};
    native(0x6C7C270, 1, args, ped);                     /* GET_PLAYER_PED(0): two slots */
    ped[2] = 1;
    if (!ped[0] || native(0x6BB9B40, 2, ped, ret) ||     /* wanted level */
        native(0x6BBA640, 3, ped, ret)) return RS_UNSAFE; /* being arrested */

    /* Same profile accessor as 0x6CC5F19. Release before calling any handler. */
    G_LOCK(G_SCRIPTLOCK);
    u64 *manager = (u64 *)G64(0xE76F510);
    u64 *user = manager ? (u64 *)manager[1] : 0;
    u64 *vt = user ? (u64 *)user[0] : 0;
    u8 *profile = vt && vt[10] ? ((u8 *(*)(void *))vt[10])(user) : 0;
    int reason = !profile ? RS_UNSAFE : profile[0x3D4] != 1 ? RS_OFF : 0;
    G_UNLOCK(G_SCRIPTLOCK);
    return reason;
}

static void finish(struct RS *s, u64 now, u32 event) {
    u32 saved_target = event_target(s);
    if (event == RS_SAVED) {
        if (s->quick) {
            s->quick_slot = s->quick_slot == s->quick_last ? s->quick_first : s->quick_slot + 1;
            s->quick_completed = s->generation;
        } else {
            s->slot = s->slot == s->last ? s->first : s->slot + 1;
            s->completed = s->generation;
        }
    }
    if (event == RS_UNCONFIRMED) s->paused = 1;
    if (!s->quick) s->due = now + s->rate * 1000 * rs_interval_seconds(s);
    ev(event, saved_target, s->generation);
    publish(IDLE);
}

static void poll(struct RS *s, u64 now, u32 token) {
    if (token == CLAIMED) return;
    volatile struct Op *op = OP;
    int same = op && (u64)op == s->op && op->meta == s->metadata;
    if (token == EXPIRED || token >= ARMED) {
        /* Keep ownership until the executor has drained this exact entry.
         * A timeout cannot cancel a job that has already been queued. */
        if (same && HEAD == s->index && COUNT && op->status == 1 &&
            (token == EXPIRED || op->phase <= 9)) {
            if (now >= s->deadline && !s->delayed) {
                s->delayed = 1;
                report(s, RS_QUEUE_DELAY);
            }
            return;
        }
        if (claim(token)) finish(s, now, now >= s->deadline ? RS_TIMEOUT : RS_LOST);
        return;
    }
    if (!s->started) {
        s->started = 1;
        s->deadline = now + s->rate * 120000;
        report(s, RS_STARTED);
    }
    if (!same) {
        finish(s, now, RS_UNCONFIRMED);
        return;
    }
    if ((op->status == 2 || op->result == 2) && !STEP && !MODE && !TASK) {
        finish(s, now, RS_FAILED);
        return;
    }
    /* SARC0000..SARC0014, not another task or the Memory2 worker. */
    u32 slot = target(s);
    u64 name = 0x3030303043524153ull + ((u64)(slot / 10) << 48) + ((u64)(slot % 10) << 56);
    /* bit 0: the game's save state machine runs for our slot in manual mode (lasts the whole save, so a per-frame
       sample cannot miss it); bit 1: the mounted-save worker was seen on SARC00nn (diagnostic only, can be too short
       to sample). Success = bit 0 and the state machine's result 0 at the end. */
    if (!(s->observed & 1) && MODE == 5 && !AUTO && SLOT == slot && RESULT == 1) s->observed |= 1;
    if (!(s->observed & 2) && TASK == 3 && G64(0xE061668) == name && !G8(0xE061670)) {
        s->observed |= 2;
        report(s, RS_WRITE);
    }
    if (!op->status && !STEP && !MODE && !TASK) {
        int ok = (s->observed & 1) && SLOT == slot && !AUTO && !RESULT;
        finish(s, now, ok ? RS_SAVED : RESULT == 2 ? RS_FAILED : RS_UNCONFIRMED);
    } else if (now >= s->deadline && !s->delayed) {
        /* Do not retry the slot while its write can still complete. */
        s->delayed = 1;
        report(s, RS_WRITE_DELAY);
    }
}

void rs_tick(u32 held, u64 rate) {
    struct RS *s = &RS_S;
    u32 token = stage();
    u32 enabled = __atomic_load_n(&s->enabled, __ATOMIC_ACQUIRE);
    if (!token && !enabled) return;
    u64 now = ticks();
    /* Latch L3 + Down even when LPZ owns the chord. Releasing R3 first
     * must not create a second press and overwrite a slot. */
    int down = (held & 0x4200) == 0x4200;
    int quick = (enabled & RS_QUICK) && down && !(held & 0xB400) && !s->held && now >= s->debounce;
    s->held = down;
    if (quick) s->debounce = now + rate * 1000;
    /* A second press must not relabel or replace an outstanding timer job. */
    if (quick && (token || s->checking))
        ev(RS_BUSY, s->quick_slot | RS_QUICK_EVENT, s->generation);
    if (token) {
        poll(s, now, token);
        return;
    }
    if (!rate) return;
    if (s->paused) {
        if (quick) ev(RS_PAUSED, s->quick_slot | RS_QUICK_EVENT, s->generation);
        return;
    }
    s->rate = rate;
    u32 interval = rs_interval_seconds(s);
    if (interval && !s->due) s->due = now + rate * 1000 * interval;
    /* The game cannot read its execute-only text. The payload checks the site
     * on demand and acknowledges this generation in writable state. */
    int checked = s->checking != CHECK_NONE;
    if (checked) {
        if (now >= s->deadline) {
            s->checking = CHECK_NONE;
            finish(s, now, RS_NO_VERIFY);
            return;
        }
        if (__atomic_load_n(&s->verified, __ATOMIC_ACQUIRE) != s->generation) return;
        s->checking = CHECK_NONE;
    } else {
        if (!quick && (!interval || now < s->due)) return;
        s->quick = quick;
    }
    if (!valid(s) || !(enabled & (s->quick ? RS_QUICK : RS_TIMER))) return;
    int reason = ready();
    if (reason) {
        if (s->quick || s->warned != (u32)reason) report(s, reason);
        if (!s->quick) {
            s->warned = reason;
            s->due = now + rate * 5000;
        }
        return;
    }
    if (!s->quick) s->warned = 0;
    if (!checked) {
        if (++s->generation < ARMED) s->generation = ARMED;
        __atomic_store_n(&s->verified, 0, __ATOMIC_RELEASE);
        s->checking = s->quick ? CHECK_HOTKEY : CHECK_TIMER;
        s->deadline = now + rate * 3000;
        report(s, RS_VERIFY);
        return;
    }
    if (!__atomic_load_n(&s->enabled, __ATOMIC_ACQUIRE)) return;
    s->index = HEAD;
    s->op = (u64)OP;
    if (!s->op || COUNT || s->index >= 24 || TAIL != s->index || !query(0x6CC5EF0, 0)) {
        finish(s, now, RS_REJECTED);
        return;
    }
    volatile struct Op *op = OP;
    u32 pos = (s->index + 1) % 24;
    if ((u64)op != s->op || op->status != 1 || HEAD != s->index || RING(pos) != s->op || !COUNT) {
        finish(s, now, RS_LOST);
        return;
    }
    s->metadata = op->meta;
    s->started = s->observed = s->delayed = 0;
    s->deadline = now + rate * 60000;
    publish(s->generation);
    report(s, RS_QUEUED);
}
