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
typedef struct { char msg[256]; } notify_t;
static int64_t now_ms(void) { return 0; }
static long file_size(const char *p) { (void)p; return 0; }
static void sceKernelSendNotificationRequest(int a, notify_t *n, size_t b, int c) {
    (void)a; (void)b; (void)c;
    assert(n->msg[0]);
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
    assert(g_rs.enabled == (expected != 0));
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

static void check_notices(void) {
    int before = notices;
    uint32_t event[] = {1, RS_SAVED, 10, 42};
    rs_event(event);
    assert(notices == before);
    FILE *log = fopen(RS_LOG, "r");
    char buf[1024] = {0};
    assert(log && fread(buf, 1, sizeof buf - 1, log) && !fclose(log));
    assert(strstr(buf, "Rotating saves ready") && strstr(buf, "Saved to slot 11"));
    g_rs.debug = 1;
    rs_event(event);
    assert(notices == before + 1);
    g_rs.debug = 0;
    event[1] = RS_FAILED;
    rs_event(event);
    assert(notices == before + 2);
}

int main(void) {
    char dir[] = "/tmp/rs-payload.XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    check_defaults();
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
    assert(rs_next() == 10);
    /* The payload is the only verifier. It must reject a missing site and
     * failed acknowledgements, and return the correct request ID on success. */
    uint32_t event[] = {1, RS_VERIFY, 10, 42};
    live.enabled = 1;
    rs_event(event);
    assert(!live.verified && !live.enabled && rs_error && notices == 1);
    rs_error = 0;
    unsigned char original[] = {0,0,0x48,0x8d,0x3d,0x57,0x56,0xab,0x05};
    memcpy(site, original, sizeof site);
    assert(rs_prepare(0));
    rs_attach();
    assert(live.enabled && live.slot == 10 && !live.minutes && !live.verified);
    assert(notices == 1);
    check_notices();
    rs_event(event);
    assert(live.verified == 42 && live.enabled && !rs_error);
    live.completed = 42;
    rs_persist();
    assert(live.persisted == 42);
    check("1", "11-15", "5", 0, 1);
    assert(rs_next() == 10);
    fail_ack = 1;
    event[3]++;
    rs_event(event);
    assert(live.verified == 42 && !live.enabled && rs_error);
    assert(!unlink(RS_LOG) && !unlink(RS_NEXT));
    assert(!chdir("/") && !rmdir(dir));
    puts("rotating saves payload: OK");
}
