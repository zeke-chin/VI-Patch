/* Story saves, PPSA38500 01.002.001. Only the script tick produces NS events.
 * The executor runs under the game's queue lock and never calls a native. */
#include "rotsave.h"
typedef unsigned char u8;
typedef unsigned u32;
typedef unsigned long long u64;

#pragma GCC visibility push(hidden)
extern u8 IMAGE[], G_SCRIPTLOCK[];
extern u8 rs_entry[];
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

/* stage: idle, executor owns initialization, running, or armed generation >= 3. */
enum { IDLE, CLAIMED, RUNNING, ARMED };
static u32 stage(void) { return __atomic_load_n(&RS_S.stage, __ATOMIC_ACQUIRE); }
static void publish(u32 v) { __atomic_store_n(&RS_S.stage, v, __ATOMIC_RELEASE); }
static int claim(u32 from) {
    return __atomic_compare_exchange_n(&RS_S.stage, &from, CLAIMED, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}
static int valid(struct RS *s) { return s->first <= s->slot && s->slot <= s->last && s->last < 15; }

#ifndef RS_TEST
static u64 ticks(void) { return __builtin_ia32_rdtsc(); }
static int hooked(void) {
    u32 rel = (u32)((u64)rs_entry - (u64)(IMAGE + RS_SITE + 5));
    return G8(RS_SITE) == 0xe9 && G8(RS_SITE + 1) == (u8)rel &&
           G8(RS_SITE + 2) == (u8)(rel >> 8) && G8(RS_SITE + 3) == (u8)(rel >> 16) &&
           G8(RS_SITE + 4) == (u8)(rel >> 24);
}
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
        meta != s->metadata || ticks() >= s->deadline || !valid(s) || MODE || STEP) {
        publish(token);
        return 0;
    }

    /* Nonnegative slot path at 0x535B318. Let the executor run phase 10. */
    u32 n = s->slot;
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

static int ready(int quick) {
    volatile struct Op *op = OP;
    if (STEP || MODE || TASK || COUNT || !op || op->status == 1 || op->type != 14 ||
        op->vt != (u64)(IMAGE + 0xA1BDFE0) || G8(0xC043071) || G8(0xC342D72) ||
        query(0x6CC6210, 0)) return RS_BUSY;                 /* story autosave in progress */
    if (query(0x6B0FF40, 0) || !G64(0xDCDBCB0) || query(0x6C7C320, 1)) return RS_UNSAFE;
    if (!quick) {
        /* Player id is always 0 (0x6C7C550). FADED_IN reads no arguments in this build. */
        if (!query(0x6C7C9A0, 1) || query(0x6CD5770, 0) || !query(0x6B19920, 0)) return RS_UNSAFE;
        u64 args[2] = {0}, ped[4] = {0}, ret[2] = {0};
        native(0x6C7C270, 1, args, ped);                     /* GET_PLAYER_PED(0): two slots */
        ped[2] = 1;
        if (!ped[0] || native(0x6BB9B40, 2, ped, ret) ||     /* wanted level */
            native(0x6BBA640, 3, ped, ret)) return RS_UNSAFE; /* being arrested */
    }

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
    u32 slot = s->slot;
    if (event == RS_SAVED) {
        s->slot = slot == s->last ? s->first : slot + 1;
        s->completed = s->generation;
    }
    s->due = now + s->rate * 60000 * s->minutes;
    ev(event, slot, s->generation);
    publish(IDLE);
}

static void poll(struct RS *s, u64 now, u32 token) {
    if (token == CLAIMED) return;
    volatile struct Op *op = OP;
    int same = op && (u64)op == s->op && op->meta == s->metadata;
    if (token >= ARMED) {
        if (now < s->deadline && same && op->status == 1 && op->phase <= 9 && HEAD == s->index) return;
        if (claim(token)) finish(s, now, now >= s->deadline ? RS_TIMEOUT : RS_LOST);
        return;
    }
    if (!s->started) {
        s->started = 1;
        s->deadline = now + s->rate * 120000;
        ev(RS_STARTED, s->slot, s->generation);
    }
    if (!same || op->status == 2 || op->result == 2) {
        finish(s, now, RS_FAILED);
        return;
    }
    /* SARC0000..SARC0014, not another task or the Memory2 worker. */
    u64 name = 0x3030303043524153ull + ((u64)(s->slot / 10) << 48) + ((u64)(s->slot % 10) << 56);
    /* bit 0: the game's save state machine runs for our slot in manual mode (lasts the whole save, so a per-frame
       sample cannot miss it); bit 1: the mounted-save worker was seen on SARC00nn (diagnostic only, can be too short
       to sample). Success = bit 0 and the state machine's result 0 at the end. */
    if (!(s->observed & 1) && MODE == 5 && !AUTO && SLOT == s->slot && RESULT == 1) s->observed |= 1;
    if (!(s->observed & 2) && TASK == 3 && G64(0xE061668) == name && !G8(0xE061670)) {
        s->observed |= 2;
        ev(RS_WRITE, s->slot, s->generation);
    }
    if (!op->status && !STEP && !MODE && !TASK) {
        int ok = (s->observed & 1) && SLOT == s->slot && !AUTO && !RESULT;
        finish(s, now, ok ? RS_SAVED : RESULT == 2 ? RS_FAILED : RS_UNCONFIRMED);
    } else if (now >= s->deadline) finish(s, now, RS_TIMEOUT);
}

void rs_tick(u32 held, u64 rate) {
    struct RS *s = &RS_S;
    u32 token = stage();
    if (!token && !__atomic_load_n(&s->enabled, __ATOMIC_ACQUIRE)) return;
    u64 now = ticks();
    int down = (held & 0xF600) == 0x4200;                    /* L3 + Down only */
    int quick = down && !s->held && now >= s->debounce;
    s->held = down;
    if (quick) s->debounce = now + rate * 1000;
    if (token) {
        if (quick) ev(RS_BUSY, s->slot, s->generation);
        poll(s, now, token);
        return;
    }
    if (!rate || !valid(s)) return;
    s->rate = rate;
    if (!s->due) s->due = now + rate * 60000 * s->minutes;
    if (!quick && (!s->minutes || now < s->due)) return;
    int reason = ready(quick);
    if (reason) {
        if (reason == RS_OFF) {
            if (!s->warned) ev(reason, s->slot, s->generation);
            s->warned = 1;
        } else if (quick) ev(reason, s->slot, s->generation);
        if (now >= s->due) s->due = now + rate * 5000;
        return;
    }
    s->warned = 0;
    if (++s->generation < ARMED) s->generation = ARMED;
    s->index = HEAD;
    s->op = (u64)OP;
    if (!s->op || COUNT || s->index >= 24 || TAIL != s->index || !hooked() || !query(0x6CC5EF0, 0)) {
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
    s->started = s->observed = 0;
    s->deadline = now + rate * 60000;
    publish(s->generation);
    ev(RS_QUEUED, s->slot, s->generation);
}
