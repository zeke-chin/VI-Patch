/* Host test. Only the simulated controller and temporary files are touched. */
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../rotsave_config.h"

#define DIR_ "."
#define RS_ENTRY 0u
#define NPC_S 0u
static struct RS g_rs, live;
static uint64_t g_base;
static unsigned char site[9];
static int fail_ack, notices;
static char message[256];
typedef struct { char msg[256]; } notify_t;
static int64_t now_ms(void) { return 0; }
static long file_size(const char *p) { (void)p; return 0; }
static void sceKernelSendNotificationRequest(int a, notify_t *n, size_t b, int c) {
    (void)a; (void)b; (void)c;
    assert(n->msg[0]);
    strcpy(message, n->msg);
    ++notices;
}
static int phys_rw(uint64_t offset, void *buf, size_t len, int write);
#include "../rotsave.h"

static int phys_rw(uint64_t offset, void *buf, size_t len, int write) {
    void *p;
    if (offset == RS_SITE - 2 && len <= sizeof site) p = site;
    else {
        assert(offset >= RS_STATE && offset + len <= RS_STATE + sizeof live);
        if (fail_ack && write && offset == RS_STATE + offsetof(struct RS, verified)) return -1;
        p = (unsigned char *)&live + (offset - RS_STATE);
    }
    if (write) memcpy(p, buf, len);
    else memcpy(buf, p, len);
    return 0;
}

static void check(const char *on, const char *slots, const char *minutes, int duplicate, int valid) {
    struct rs_config c = {0};
    if (on) assert(rs_config_key(&c, "Rotating saves", on));
    if (slots) assert(rs_config_key(&c, "Rotating save slots", slots));
    if (minutes) assert(rs_config_key(&c, "Rotating save minutes", minutes));
    if (duplicate) assert(rs_config_key(&c, "ROTATING SAVE SLOTS", "11-15"));
    assert(!rs_config_key(&c, "Language", "auto"));
    g_rs.enabled = 1;
    assert(rs_config_apply(&c, &g_rs) == valid);
    if (!valid) assert(!g_rs.enabled);
}

static void check_seconds(const char *value, unsigned expected) {
    struct rs_config c = {0};
    assert(rs_config_key(&c, "Rotating saves", "1"));
    assert(rs_config_key(&c, "Rotating save slots", "11-12"));
    assert(rs_config_key(&c, "Rotating save seconds", value));
    assert(rs_config_apply(&c, &g_rs) == (expected != 0));
    assert(!g_rs.minutes && rs_interval_seconds(&g_rs) == expected);
    assert((g_rs.enabled & RS_TIMER) == (expected != 0));
    if (expected) {
        struct rs_config mixed = c;
        assert(rs_config_key(&mixed, "Rotating save minutes", "0"));
        assert(!rs_config_apply(&mixed, &g_rs) && !g_rs.enabled);
        assert(rs_config_key(&c, "Rotating save seconds", "6"));
        assert(!rs_config_apply(&c, &g_rs) && !g_rs.enabled);
    }
}

static void check_defaults(void) {
    /* Apply the generated file, a legacy config and a standalone opt-out. */
    FILE *f = tmpfile();
    assert(f);
    rs_defaults(f);
    rewind(f);
    struct rs_config c = {0};
    char buf[128];
    while (fgets(buf, sizeof buf, f)) {
        char *eq = strchr(buf, '=');
        assert(eq);
        *eq = 0;
        assert(rs_config_key(&c, buf, eq + 1));
    }
    assert(!ferror(f) && !fclose(f));
    assert(rs_config_apply(&c, &g_rs) && g_rs.enabled && !g_rs.debug);
    assert(g_rs.first == 10 && g_rs.last == 14 && rs_interval_seconds(&g_rs) == 300);
    assert(g_rs.enabled == (RS_TIMER | RS_QUICK) && g_rs.quick_first == 8 && g_rs.quick_last == 9);
    check(NULL, NULL, NULL, 0, 1);
    assert(g_rs.enabled && !g_rs.debug && g_rs.minutes == 5 && !g_rs.seconds);
    assert(g_rs.first == 10 && g_rs.last == 14);
    check("0", NULL, NULL, 0, 1);
    assert(!g_rs.enabled);
    check("0", "11-12", "0", 0, 1);
    assert(!g_rs.enabled && g_rs.last == 11 && !rs_interval_seconds(&g_rs));
    c = (struct rs_config){0};
    assert(rs_config_key(&c, "Rotating save slots", "11-15"));
    assert(rs_config_key(&c, "Rotating saves", "1"));
    assert(rs_config_key(&c, "Rotating save minutes", "5"));
    assert(rs_config_apply(&c, &g_rs) && g_rs.enabled && !g_rs.debug);
    struct rs_config invalid = c;
    assert(rs_config_key(&invalid, "Rotating save debug", "2"));
    assert(!rs_config_apply(&invalid, &g_rs) && !g_rs.enabled);
    assert(rs_config_key(&c, "Rotating save debug", "1"));
    assert(rs_config_apply(&c, &g_rs) && g_rs.enabled && g_rs.debug);
    assert(rs_config_key(&c, "Rotating save debug", "0"));
    assert(!rs_config_apply(&c, &g_rs) && !g_rs.enabled);
}

static void check_quick_config(void) {
    struct rs_config c = {0}, both;
    assert(rs_config_key(&c, "Quick save", "1"));
    assert(!rs_config_apply(&c, &g_rs) && !g_rs.enabled);
    assert(rs_config_key(&c, "Quick save slots", "9-10"));
    assert(rs_config_apply(&c, &g_rs) && g_rs.enabled == RS_QUICK && !rs_interval_seconds(&g_rs));
    both = c;
    assert(rs_config_key(&c, "Rotating saves", "0"));
    assert(rs_config_apply(&c, &g_rs) && g_rs.enabled == RS_QUICK);
    assert(rs_config_key(&c, "Quick save", "0"));
    assert(!rs_config_apply(&c, &g_rs) && !g_rs.enabled);
    assert(rs_config_key(&both, "Rotating saves", "1"));
    assert(rs_config_key(&both, "Rotating save minutes", "5"));
    c = both;
    assert(rs_config_key(&c, "Rotating save slots", "10-14"));
    assert(!rs_config_apply(&c, &g_rs) && !g_rs.enabled);
    assert(rs_config_key(&both, "Rotating save slots", "11-15"));
    assert(rs_config_apply(&both, &g_rs) && g_rs.enabled == (RS_TIMER | RS_QUICK));
    both.quick = 0;
    assert(rs_config_apply(&both, &g_rs) && g_rs.enabled == RS_TIMER);
    c = (struct rs_config){0};
    assert(rs_config_key(&c, "Quick save slots", "9-10"));
    assert(!rs_config_apply(&c, &g_rs) && !g_rs.enabled);
    c = (struct rs_config){0};
    assert(rs_config_key(&c, "Quick save", "1"));
    assert(rs_config_key(&c, "Quick save slots", "0-10"));
    assert(!rs_config_apply(&c, &g_rs) && !g_rs.enabled);
    check("1", "8-12", "3", 0, 1); /* legacy overlapping range keeps its timer */
    assert(g_rs.enabled == RS_TIMER);
}

static void check_notices(void) {
    int before = notices;
    uint32_t event[] = {1, RS_SAVED, 10, 42};
    rs_event(event);
    FILE *log = fopen(RS_LOG, "r");
    char buf[1024] = {0};
    assert(log && fread(buf, 1, sizeof buf - 1, log) && !fclose(log));
    assert(strstr(buf, "Rotating saves ready") && strstr(buf, "Saved to slot 11"));
    for (unsigned debug = 0; debug <= 1; debug++) {
        g_rs.debug = debug;
        for (event[1] = RS_QUEUED; event[1] <= RS_PAUSED; ++event[1])
            if (event[1] != RS_VERIFY) rs_event(event);
        assert(notices == before);
    }
    g_rs.debug = 0;
    event[2] = 8 | RS_QUICK_EVENT;
    for (event[1] = RS_QUEUED; event[1] <= RS_WRITE; ++event[1]) rs_event(event);
    assert(notices == before);
    const struct { unsigned code; const char *text; } cases[] = {
        {RS_SAVED, "快捷存档成功（槽位 9）"}, {RS_UNSAFE, "当前无法存档"},
        {RS_OFF, "请在游戏设置中开启自动存档"}, {RS_BUSY, "正在存档"},
        {RS_REJECTED, "当前无法存档"}, {RS_TIMEOUT, "存档失败"}, {RS_FAILED, "存档失败"},
        {RS_UNCONFIRMED, "结果未确认"}, {RS_PAUSED, "已暂停写入"}
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        event[1] = cases[i].code;
        rs_event(event);
        ++before;
        assert(notices == before && strstr(message, cases[i].text));
    }
}

static void check_cursor_resume(void) {
    /* Fit every configured range, including the original sequential policy
     * for any size other than five. Simulate a relaunch after every write. */
    static const unsigned pattern[] = {0, 1, 2, 0, 1, 3, 0, 1, 4};
    for (unsigned first = 0; first < 15; ++first) {
        for (unsigned count = 1; count <= 15 - first; ++count) {
            struct RS cfg = {.first = first, .last = first + count - 1, .enabled = RS_TIMER};
            live = cfg;
            rs_load_cursors(&live);
            unsigned period = count == 5 ? 9 : count;
            for (unsigned i = 0; i < period; ++i) {
                assert(live.slot == first + (count == 5 ? pattern[i] : i));
                rs_advance_timer(&live);
                live.completed = i + 1;
                rs_persist();
                assert(!rs_pending(&live));
                struct RS restarted = cfg;
                rs_load_cursors(&restarted);
                assert(restarted.slot == live.slot && restarted.history_slot == live.history_slot);
                live = restarted;
            }
            assert(live.slot == first);
            assert(!unlink(RS_NEXT));
        }
    }
    /* Legacy cursors must keep the selected physical slot, even in the
     * middle of a cycle. Ignore stale, invalid or missing history slots. */
    const struct { const char *data; unsigned next, history; } cases[] = {
        {"11\n", 11, 13}, {"12\n", 12, 13}, {"13\n", 13, 13}, {"14\n", 14, 14},
        {"15\n", 15, 15}, {"12\n15\n", 12, 15}, {"11\n14\n", 11, 14},
        {"12\n10\n", 12, 13}, {"12\n16\n", 12, 13}, {"12\n14x", 12, 13},
        {"15\n13\n", 15, 15}, {"0\n", 11, 13}, {"x", 11, 13}
    };
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; ++i) {
        FILE *f = fopen(RS_NEXT, "w");
        assert(f && fputs(cases[i].data, f) >= 0 && !fclose(f));
        live = rs_initial;
        rs_load_cursors(&live);
        assert(live.slot + 1 == cases[i].next && live.history_slot + 1 == cases[i].history);
    }
    assert(!unlink(RS_NEXT));
    live = (struct RS){0};
}

int main(void) {
    char dir[] = "/tmp/rs-payload.XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    check_defaults();
    check_quick_config();
    check_cursor_resume();
    check("1", NULL, NULL, 0, 0);
    check("1", "11-11", NULL, 0, 0);
    check("1", NULL, "0", 0, 0);
    check("1", "11-11", "0", 1, 0);
    check("2", "11-11", "0", 0, 0);
    const char *bad_ranges[] = {"11", "", "11-11 # test", "11-", "-1-1", "0-1",
                                "12-11", "11-16", "11-11-12", "11-99999999999999"};
    for (size_t i = 0; i < sizeof bad_ranges / sizeof *bad_ranges; i++)
        check("1", bad_ranges[i], "0", 0, 0);
    const char *bad_times[] = {"", "-1", "5m", "0 # test", "1441", "0.5"};
    for (size_t i = 0; i < sizeof bad_times / sizeof *bad_times; i++)
        check("1", "11-11", bad_times[i], 0, 0);
    check("1", "1-15", "1440", 0, 1);
    assert(g_rs.first == 0 && g_rs.last == 14 && g_rs.minutes == 1440);
    assert(rs_interval_seconds(&g_rs) == 86400);
    check_seconds("5", 5);
    check_seconds(" 86400\r\n", 86400);
    check_seconds("0", 0);
    check_seconds("4", 0);
    check_seconds("86401", 0);
    check_seconds("5s", 0);
    check_seconds("5.0", 0);
    check("0", "11-15", "5", 0, 1);
    assert(!g_rs.enabled);
    check("1\r\n", " 11 - 11 \r\n", "\t0\n", 0, 1);
    assert(g_rs.enabled && g_rs.first == 10 && g_rs.last == 10 && !g_rs.minutes);
    FILE *f = fopen(RS_NEXT, "w");
    assert(f && fprintf(f, "14\n") > 0 && !fclose(f));
    struct RS restored = g_rs;
    rs_load_cursors(&restored);
    assert(restored.slot == 10);
    /* The payload is the only verifier. It must reject a missing site and
     * failed acknowledgements, and return the correct request ID on success. */
    uint32_t event[] = {1, RS_VERIFY, 10, 42};
    live.enabled = 1;
    rs_event(event);
    assert(!live.verified && !live.enabled && rs_error && notices == 0);
    rs_error = 0;
    unsigned char original[] = {0,0,0x48,0x8d,0x3d,0x57,0x56,0xab,0x05};
    memcpy(site, original, sizeof site);
    assert(rs_prepare(0));
    rs_attach();
    assert(live.enabled && live.slot == 10 && !live.minutes && !live.verified);
    assert(notices == 0);
    check_notices();
    rs_event(event);
    assert(live.verified == 42 && live.enabled && !rs_error);
    live.completed = 42;
    live.quick_completed = 43;
    live.quick_slot = 9;
    assert(!mkdir(QS_NEXT ".tmp", 0700));
    rs_persist();
    assert(live.persisted == 42 && !live.quick_persisted && rs_io_error == RS_QUICK);
    assert(!rmdir(QS_NEXT ".tmp"));
    rs_persist();
    assert(live.quick_persisted == 43 && !rs_pending(&live) && !rs_io_error);
    rs_load_cursors(&restored);
    assert(restored.quick_slot == 9);
    restored.quick_first = 6;
    restored.quick_last = 7;
    rs_load_cursors(&restored);
    assert(restored.quick_slot == 6);
    check("1", "11-15", "5", 0, 1);
    live.enabled = 0;
    rs_attach();
    assert(live.quick_slot == 9 && live.slot == 10 && live.history_slot == 12);
    fail_ack = 1;
    int before = notices;
    event[2] = 9 | RS_QUICK_EVENT;
    event[3]++;
    rs_event(event);
    assert(!live.verified && !live.enabled && rs_error && notices == before + 1);
    assert(!unlink(RS_LOG) && !unlink(RS_NEXT) && !unlink(QS_NEXT));
    assert(!chdir("/") && !rmdir(dir));
    puts("rotating saves payload: OK");
}
