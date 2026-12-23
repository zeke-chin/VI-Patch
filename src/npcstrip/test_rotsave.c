/* Host test: cc -Wall -Wextra -O2 test_rotsave.c -o /tmp/test_rotsave */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#define RS_TEST
static unsigned long long now;
static unsigned long long ticks(void) { return now; }
static unsigned native(unsigned, int, unsigned long long *, unsigned long long *);
static void title(unsigned);
#include "rotsave.c"

_Alignas(16) u8 IMAGE[0xe800000], G_SCRIPTLOCK[1];
struct RS RS_S;
static struct Op op;
static unsigned last, warnings, requests, lock, wanted, reject;
static unsigned arrested, no_control, switching, faded, missing_ped, queue_delays, write_delays;
static u8 profile[1024];
static unsigned event_slot, hotkey;

void ev(u32 code, u32 slot, u32 generation) {
    hotkey = !!(slot & RS_QUICK_EVENT);
    event_slot = slot & ~RS_QUICK_EVENT;
    assert(event_slot < 15 && generation == RS_S.generation);
    if (code != RS_BUSY && code != RS_PAUSED) assert(RS_S.quick == hotkey);
    last = code;
    if (code == RS_OFF) warnings++;
    if (code == RS_QUEUE_DELAY) queue_delays++;
    if (code == RS_WRITE_DELAY) write_delays++;
}
void G_LOCK(void *p) { assert(p == G_SCRIPTLOCK && !lock); lock = 1; }
void G_UNLOCK(void *p) { assert(p == G_SCRIPTLOCK && lock); lock = 0; }
static u8 *get_profile(void *p) { assert(p && lock); return profile; }
static void title(unsigned n) {
    assert(n == SLOT && n < 15 && MODE == 5 && !AUTO && !STEP);
    snprintf((char *)IMAGE + 0xc045230, 22, "SARC%04u", n);
}
static u32 native(u32 rva, int argc, u64 *args, u64 *ret) {
    assert(!lock);
    switch (rva) {
    case 0x6CC6210: case 0x6B0FF40: assert(!argc); return 0;
    case 0x6CD5770: assert(!argc); return switching;
    case 0x6C7C320: assert(argc == 1); return 0;
    case 0x6C7C9A0: assert(argc == 1); return !no_control;
    case 0x6B19920: assert(!argc); return !faded;
    case 0x6C7C270: assert(argc == 1 && !args[0]); ret[0] = missing_ped ? 0 : 42; ret[1] = 71; return ret[0];
    case 0x6BB9B40: assert(argc == 2 && args[0] == 42 && args[1] == 71); return wanted;
    case 0x6BBA640: assert(argc == 3 && args[2] == 1); return arrested;
    case 0x6CC5EF0:
        assert(!argc && !COUNT && stage() == IDLE);
        assert(RS_S.enabled && RS_S.verified == RS_S.generation && !RS_S.checking);
        requests++;
        if (reject) return 0;
        op.status = op.result = 1;
        op.phase = 0;
        op.meta++;
        TAIL = (TAIL + 1) % 24;
        RING(TAIL) = (u64)&op;
        COUNT = 1;
        return 1;
    default: assert(0); return 0;
    }
}
static void tick(u64 delta, unsigned pad) { now += delta; rs_tick(pad, 1); }
static void press(void) {
    tick(1000, 0);
    tick(1, 0x4200);
}
static void acknowledge(void) {
    assert(last == RS_VERIFY && RS_S.checking && !COUNT);
    RS_S.verified = RS_S.generation;
    tick(50, 0);
}
static void submit(void) {
    press();
    acknowledge();
    assert(last == RS_QUEUED && stage() >= ARMED);
}
static void dequeue(void) {
    HEAD = TAIL;
    COUNT = op.status = STEP = MODE = TASK = 0;
}
static void complete(int observed, unsigned result) {
    op.phase = 9;
    assert(rs_redirect(&op, op.meta) && STEP == 1);
    assert(!rs_redirect(&op, op.meta));
    assert(SLOT == target(&RS_S));
    op.phase = 10;
    RESULT = 1;
    if (!observed) MODE = 6;              /* 0: the save never ran for our slot in manual mode */
    if (observed == 1) {                  /* 1: ran and the mounted-save worker was sampled */
        TASK = 3;
        memcpy(IMAGE + 0xe061668, IMAGE + 0xc045230, 9);
    }                                     /* 2: ran, the worker was too short to sample */
    tick(20, 0);
    assert(last == (observed == 1 ? RS_WRITE : RS_STARTED));
    dequeue();
    RESULT = result;
    tick(20, 0);
    assert(stage() == IDLE);
}

static void check_retention(void) {
    static const unsigned order[] = {11, 12, 13, 11, 12, 14, 11, 12, 15};
    unsigned written[5] = {0};
    RS_S.last = 14;
    RS_S.history_slot = 12;
    RS_S.minutes = 5;
    RS_S.due = 0;
    tick(1, 0);
    /* Age is measured in successful timer intervals, excluding the time
     * needed to write. Test all three age sets across repeated wraps. */
    for (unsigned n = 1; n <= 27; ++n) {
        unsigned expected = order[(n - 1) % 9] - 1;
        unsigned before = requests;
        tick(299999, 0);
        assert(requests == before && !RS_S.checking);
        tick(1, 0);
        assert(RS_S.checking == CHECK_TIMER && RS_S.slot == expected);
        acknowledge();
        complete(1, 0);
        assert(requests == before + 1 && RS_S.due == now + 300000);
        assert(last == RS_SAVED && !hotkey && event_slot == expected && SLOT == expected);
        written[expected - 10] = n;
        if (n < 9) continue;
        unsigned ages = 0;
        for (unsigned i = 0; i < 5; ++i) {
            assert(written[i] && n - written[i] <= 8);
            ages |= 1u << (n - written[i]);
        }
        assert(ages == (7u | (1u << (3 + n % 3)) | (1u << (6 + n % 3))));
    }
    assert(RS_S.slot == 10 && RS_S.history_slot == 12);
}

static void check_timer_failure(void) {
    /* While slot 14 is due, a block, a failed write and a quick save
     * must all leave that target intact. Only success advances to 15. */
    RS_S.slot = RS_S.history_slot = 13;
    unsigned completed = RS_S.completed;
    wanted = 1;
    tick(300000, 0);
    assert(!RS_S.checking && RS_S.due == now + 5000);
    wanted = 0;
    tick(5000, 0);
    acknowledge();
    complete(1, 2);
    assert(last == RS_FAILED && !hotkey && RS_S.completed == completed);
    assert(RS_S.slot == 13 && RS_S.history_slot == 13);
    u64 due = RS_S.due;
    submit();
    complete(2, 0);
    assert(hotkey && RS_S.slot == 13 && RS_S.history_slot == 13 && RS_S.due == due);
    tick(due - now, 0);
    acknowledge();
    complete(1, 0);
    assert(last == RS_SAVED && event_slot == 13 && !hotkey);
    assert(RS_S.slot == 10 && RS_S.history_slot == 14);
}

int main(void) {
    /* No stand-in for hooked(). Reading the fake game text must fault here. */
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    u64 text = ((u64)IMAGE + page - 1) & ~(u64)(page - 1);
    assert(mprotect((void *)text, 0x8f00000, PROT_NONE) == 0);
    u64 vt[11] = {[10] = (u64)get_profile}, user[] = {(u64)vt}, manager[] = {0, (u64)user};
    G64(0xe76f510) = (u64)manager;
    G64(0xc042f20) = (u64)&op;
    G64(0xdcdbcb0) = 1;
    op.vt = (u64)(IMAGE + 0xa1bdfe0);
    op.type = 14;
    HEAD = TAIL = 23;
    RS_S = (struct RS){.enabled = RS_TIMER | RS_QUICK, .first = 10, .last = 14, .slot = 10, .minutes = 5,
                       .quick_first = 8, .quick_last = 9, .quick_slot = 8};
    assert(!rs_redirect(&op, 0));
    tick(1, 0);
    tick(300000, 0);
    tick(5000, 0);
    assert(warnings == 1 && !requests);
    profile[0x3d4] = 1;
    wanted = 1;
    tick(5000, 0);
    wanted = 0;
    tick(4999, 0);
    assert(!requests);
    tick(1, 0);
    assert(!requests && RS_S.checking);
    acknowledge();
    assert(requests == 1 && stage() >= ARMED);
    complete(1, 0);
    assert(last == RS_SAVED && RS_S.slot == 11 && RS_S.due == now + 300000);
    RS_S.minutes = 0;
    tick(400000, 0x4400);
    assert(requests == 1 && !RS_S.checking);   /* R3 + Down controls gyro */
    tick(1000, 0x4600);
    assert(requests == 1 && !RS_S.checking);   /* L3 + R3 + Down belongs to LPZ */
    tick(1000, 0x4200);
    assert(requests == 1 && !RS_S.checking);   /* releasing R3 first must not save */
    /* Neither trigger can bypass the player checks. */
    unsigned *unsafe[] = {&wanted, &arrested, &no_control, &switching, &faded, &missing_ped};
    for (unsigned i = 0; i < sizeof unsafe / sizeof unsafe[0]; ++i) {
        *unsafe[i] = 1;
        press();
        assert(last == RS_UNSAFE && !RS_S.checking && requests == 1);
        RS_S.minutes = 5;
        RS_S.due = now;
        tick(1, 0);
        assert(RS_S.due == now + 5000 && !RS_S.checking && requests == 1);
        RS_S.minutes = 0;
        *unsafe[i] = 0;
    }
    press();
    wanted = 3;                     /* changed while the payload was checking */
    acknowledge();
    assert(last == RS_UNSAFE && requests == 1);
    wanted = 0;
    press();
    unsigned old = RS_S.generation;
    tick(3000, 0);
    assert(last == RS_NO_VERIFY && !RS_S.checking && requests == 1);
    press();
    RS_S.verified = old;
    tick(50, 0x4200);
    assert(RS_S.checking && !COUNT && requests == 1);
    RS_S.verified = RS_S.generation;
    tick(3000, 0x4200);              /* even a matching late response cannot fire */
    assert(last == RS_NO_VERIFY && !COUNT && requests == 1);
    tick(2000, 0x4200);
    assert(!RS_S.checking);         /* held hotkey is not a second press */
    submit();
    complete(1, 2);
    assert(last == RS_FAILED && RS_S.quick_slot == 8);
    submit();
    op.phase = 9;
    HEAD++;
    assert(!rs_redirect(&op, op.meta));
    HEAD--;
    assert(!rs_redirect(&op, op.meta + 1));
    tick(60000, 0);
    assert(last == RS_QUEUE_DELAY && stage() >= ARMED && COUNT);
    unsigned before = requests;
    press();
    assert(last == RS_BUSY && requests == before && queue_delays == 1);
    assert(!rs_redirect(&op, op.meta + 1));   /* foreign request is never consumed */
    assert(rs_redirect(&op, op.meta) && stage() == EXPIRED && !STEP && !MODE);
    op.phase = 10;
    tick(100, 0);
    assert(stage() == EXPIRED && !STEP && queue_delays == 1);
    dequeue();
    tick(1, 0);
    assert(last == RS_TIMEOUT && stage() == IDLE && RS_S.quick_slot == 8);
    assert(!rs_redirect(&op, op.meta));

    /* Executor reaches the deadline before the polling tick. */
    submit();
    op.phase = 9;
    now = RS_S.deadline;
    assert(rs_redirect(&op, op.meta) && stage() == EXPIRED && !STEP && !MODE);
    dequeue();
    tick(1, 0);
    assert(last == RS_TIMEOUT && RS_S.quick_slot == 8);
    reject = 1;
    press();
    acknowledge();
    assert(last == RS_REJECTED && !rs_redirect(&op, op.meta));
    reject = 0;
    /* A slow write stays owned and advances exactly once on late success. */
    submit();
    op.phase = 9;
    assert(rs_redirect(&op, op.meta));
    op.phase = 10;
    RESULT = 1;
    tick(10, 0);
    before = requests;
    tick(120001, 0);
    assert(last == RS_WRITE_DELAY && stage() == RUNNING && RS_S.quick_slot == 8);
    press();
    tick(120001, 0);
    assert(requests == before && write_delays == 1 && RS_S.quick_slot == 8);
    dequeue();
    RESULT = 0;
    tick(1, 0);
    assert(last == RS_SAVED && RS_S.quick_slot == 9 && RS_S.quick_completed == RS_S.generation);
    tick(1, 0);
    assert(RS_S.quick_slot == 9 && !RS_S.checking);
    /* Even an error result must not free the slot while the worker is active. */
    submit();
    op.phase = 9;
    assert(rs_redirect(&op, op.meta));
    op.phase = 10;
    RESULT = 1;
    tick(20, 0);
    op.result = 2;
    TASK = 3;
    tick(120001, 0);
    assert(stage() == RUNNING && RS_S.quick_slot == 9 && write_delays == 2);
    dequeue();
    RESULT = 2;
    tick(10, 0);
    assert(last == RS_FAILED && stage() == IDLE && RS_S.quick_slot == 9);
    for (unsigned n = 0; n < 4; n++) {
        submit();
        assert(RS_S.quick_slot == 9 - n % 2 && RS_S.slot == 11);
        complete(1, 0);
        assert(hotkey && last == RS_SAVED && event_slot == 9 - n % 2 && RS_S.slot == 11);
    }
    RS_S.quick_first = RS_S.quick_last = RS_S.quick_slot = 8;
    for (int i = 0; i < 3; ++i) {
        submit();
        complete(2, 0);
        assert(last == RS_SAVED && RS_S.quick_slot == 8);
    }
    RS_S.quick_last = RS_S.quick_slot = 15;
    press();
    assert(stage() == IDLE && !RS_S.checking);
    RS_S.quick_last = 9;
    RS_S.quick_slot = 8;
    RS_S.slot = 10;
    /* The test timer waits five full seconds after each completion. A slow
     * queue cannot accumulate more requests or eat the next interval. */
    RS_S.last = 11;
    RS_S.seconds = 5;
    RS_S.due = 0;
    tick(1, 0);
    for (unsigned i = 0; i < 2; i++) {
        before = requests;
        tick(4999, 0);
        assert(!RS_S.checking && requests == before);
        tick(1, 0);
        assert(RS_S.checking == CHECK_TIMER);
        acknowledge();
        tick(7500, 0);
        assert(requests == before + 1 && COUNT == 1 && !RS_S.checking);
        complete(1, 0);
        assert(last == RS_SAVED && RS_S.slot == 11 - i && RS_S.due == now + 5000);
    }
    RS_S.seconds = 0;
    check_retention();
    check_timer_failure();
    RS_S.quick_slot = 8;
    /* The shortcut wins a simultaneous deadline. The timer is still due
     * after the quick save and accepts no second request while checking. */
    RS_S.due = now + 1001;
    u64 due = RS_S.due;
    submit();
    assert(RS_S.quick && RS_S.quick_slot == 8 && RS_S.due == due);
    complete(1, 0);
    assert(hotkey && event_slot == 8 && RS_S.quick_slot == 9 && RS_S.slot == 10 && RS_S.due == due);
    tick(1, 0);
    assert(RS_S.checking == CHECK_TIMER && !hotkey && event_slot == 10);
    unsigned pending = RS_S.generation;
    press();
    assert(last == RS_BUSY && hotkey && RS_S.checking == CHECK_TIMER && !RS_S.quick);
    RS_S.verified = pending;
    tick(1, 0);
    assert(last == RS_QUEUED && !hotkey && event_slot == 10);
    press();
    assert(hotkey && last == RS_BUSY);
    complete(2, 0);
    assert(!hotkey && last == RS_SAVED && event_slot == 10 && RS_S.slot == 11 && RS_S.quick_slot == 9);
    due = RS_S.due;
    submit();
    complete(1, 2);
    assert(last == RS_FAILED && hotkey && RS_S.quick_slot == 9 && RS_S.due == due);
    submit();
    complete(1, 0);
    assert(RS_S.slot == 11 && RS_S.history_slot == 14 && RS_S.quick_slot == 8 && RS_S.due == due);
    RS_S.enabled = RS_TIMER;
    before = requests;
    press();
    assert(!RS_S.checking && requests == before);
    RS_S.enabled = RS_QUICK;
    tick(600000, 0);
    assert(!RS_S.checking && requests == before);
    profile[0x3d4] = 0;
    press(); press();
    assert(last == RS_OFF && hotkey && warnings == 3);
    profile[0x3d4] = 1;
    RS_S.enabled = RS_TIMER | RS_QUICK;
    RS_S.minutes = 0;
    submit();
    complete(0, 0);
    assert(last == RS_UNCONFIRMED && RS_S.paused && hotkey && RS_S.quick_slot == 8);
    before = requests;
    press();
    assert(last == RS_PAUSED);
    RS_S.minutes = 5;
    tick(500000, 0);
    assert(requests == before && !RS_S.checking);
    assert(mprotect((void *)text, 0x8f00000, PROT_READ | PROT_WRITE) == 0);
    puts("rotating saves: OK");
}
