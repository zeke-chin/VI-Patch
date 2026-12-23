/* Payload side of npcstrip/rotsave.c. Only this process touches the filesystem. */
#define RS_DIR DIR_                          /* /data/vi-patch, like vipatch.txt */
#define RS_LOG RS_DIR "/rotsave.log"
#define RS_NEXT RS_DIR "/rotsave.next"
#define QS_NEXT RS_DIR "/quicksave.next"
#define RS_SITE 0x658FBD2u   /* payload only: game text is execute-only */
static int rs_error, rs_io_error;
static void rs_verify(unsigned generation);

static void rs_message(int show, const char *fmt, ...) {
    notify_t n = {0};
    strcpy(n.msg, "VI-Patch: ");
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(n.msg + 10, sizeof n.msg - 10, fmt, ap);
    va_end(ap);
    mkdir(RS_DIR, 0777);
    FILE *f = fopen(RS_LOG, file_size(RS_LOG) > 65536 - (long)sizeof n ? "w" : "a");
    if (f) {
        fprintf(f, "%lld %s\n", (long long)now_ms(), n.msg);
        fclose(f);
    }
    if (show) sceKernelSendNotificationRequest(0, &n, sizeof n, 0);
}

static void rs_event(const uint32_t *e) {
    unsigned slot = (e[2] & ~RS_QUICK_EVENT) + 1;
    int quick = !!(e[2] & RS_QUICK_EVENT);
    if (slot > 15) return;
    if (g_rs.debug)
        rs_message(0, "%s request %u, slot %u, event %u", quick ? "quick" : "timer", e[3], slot, e[1]);
    switch (e[1]) {
    case RS_VERIFY:
        rs_verify(e[3]);
        if (quick && rs_error) rs_message(1, "当前无法存档，请检查存档插件");
        break;
    case RS_QUEUED: case RS_STARTED: case RS_WRITE: break;
    case RS_SAVED:
        if (quick) rs_message(1, "快捷存档成功（槽位 %u）", slot);
        else rs_message(0, "Saved to slot %u", slot);
        break;
    case RS_OFF: rs_message(quick, "当前无法存档，请在游戏设置中开启自动存档"); break;
    case RS_BUSY: rs_message(quick, "正在存档，请稍候"); break;
    case RS_UNSAFE: case RS_REJECTED: rs_message(quick, "当前无法存档"); break;
    case RS_NO_VERIFY: case RS_LOST: case RS_TIMEOUT: case RS_FAILED:
        rs_message(quick, "存档失败，请重试（槽位 %u）", slot);
        break;
    case RS_QUEUE_DELAY: case RS_WRITE_DELAY:
        rs_message(0, "Still waiting for slot %u, no retry until resolved", slot);
        break;
    case RS_UNCONFIRMED: case RS_PAUSED:
        rs_message(quick, "存档结果未确认，已暂停写入，请检查存档后重启游戏");
        break;
    }
}

static unsigned rs_read_slot(FILE *f, unsigned first, unsigned last) {
    char buf[32], *end;
    if (!f || !fgets(buf, sizeof buf, f)) return first;
    long n = strtol(buf, &end, 10);
    if (n < 1 || n > 15 || (unsigned)n <= first || (unsigned)n > last + 1) return first;
    if (*end == '\r') ++end;
    return !*end || *end == '\n' ? (unsigned)n - 1 : first;
}

/* Line 1 remains the next physical slot. An older file ends there. Once
 * the next write is a history slot it already identifies the cycle exactly. */
static void rs_load_cursors(struct RS *s) {
    FILE *f = fopen(RS_NEXT, "r");
    s->slot = rs_read_slot(f, s->first, s->last);
    if (rs_five_slots(s))
        s->history_slot = s->slot >= s->first + 2 ? s->slot : rs_read_slot(f, s->first + 2, s->last);
    if (f) fclose(f);
    f = fopen(QS_NEXT, "r");
    s->quick_slot = rs_read_slot(f, s->quick_first, s->quick_last);
    if (f) fclose(f);
}

/* Acknowledge each cursor separately. A quick save and a timer save can both
 * complete between polls, and an I/O failure on one must not lose the other. */
static void rs_store_cursor(const struct RS *s, unsigned channel) {
    int quick = channel == RS_QUICK;
    unsigned completed = quick ? s->quick_completed : s->completed;
    if (completed == (quick ? s->quick_persisted : s->persisted)) return;
    unsigned slot = quick ? s->quick_slot : s->slot;
    if (slot > 14) return;
    const char *path = quick ? QS_NEXT : RS_NEXT;
    const char *tmp = quick ? QS_NEXT ".tmp" : RS_NEXT ".tmp";
    size_t ack = quick ? offsetof(struct RS, quick_persisted) : offsetof(struct RS, persisted);
    mkdir(RS_DIR, 0777);
    FILE *f = fopen(tmp, "w");
    int ok = f && fprintf(f, "%u\n", slot + 1) > 0;
    if (ok && !quick && rs_five_slots(s))
        ok = fprintf(f, "%u\n", s->history_slot + 1) > 0;
    if (f && fclose(f)) ok = 0;
    if (!ok || rename(tmp, path)) {
        if (!(rs_io_error & channel)) rs_message(0, "Could not remember next slot in %s", path);
        rs_io_error |= channel;
        return;
    }
    rs_io_error &= ~channel;
    phys_rw(g_base + RS_STATE + ack, &completed, 4, 1);
}

static int rs_pending(const struct RS *s) {
    return s->completed != s->persisted || s->quick_completed != s->quick_persisted;
}

static void rs_persist(void) {
    struct RS s;
    if (phys_rw(g_base + RS_STATE, &s, sizeof s, 0) || s.stage || !rs_pending(&s)) return;
    rs_store_cursor(&s, RS_TIMER);
    rs_store_cursor(&s, RS_QUICK);
}

/* Only change the first five bytes, inside the aligned qword at site - 2.
 * Validate all seven bytes including the untouched tail on install and detach. */
enum { RS_ORIGINAL, RS_HOOKED, RS_UNKNOWN };
static int rs_site(int want) {
    static const uint8_t orig[] = {0x48,0x8d,0x3d,0x57,0x56,0xab,0x05};
    uint8_t hook[] = {0xe9,0,0,0,0,0xab,0x05};
    int32_t rel = RS_ENTRY - (RS_SITE + 5);
    memcpy(hook + 1, &rel, 4);
    uint64_t at = g_base + RS_SITE - 2;
    uint8_t q[9], chk[9];
    if (phys_rw(at, q, sizeof q, 0)) return RS_UNKNOWN;
    int state = !memcmp(q + 2, orig, 7) ? RS_ORIGINAL :
                !memcmp(q + 2, hook, 7) ? RS_HOOKED : RS_UNKNOWN;
    if (want == RS_UNKNOWN || state == RS_UNKNOWN || state == want) return state;
    memcpy(q + 2, want == RS_HOOKED ? hook : orig, 5);
    if (phys_rw(at, q, 8, 1) || phys_rw(at, chk, sizeof chk, 0) ||
        memcmp(chk, q, sizeof q)) return RS_UNKNOWN;
    return want;
}

static void rs_fail(void) {
    if (!rs_error) rs_message(0, "Saves unavailable: hook or state mismatch");
    rs_error = 1;
}

static void rs_verify(unsigned generation) {
    if (!g_rs.enabled || rs_error) return;
    if (rs_site(RS_UNKNOWN) != RS_HOOKED ||
        phys_rw(g_base + RS_STATE + offsetof(struct RS, verified), &generation, sizeof generation, 1)) {
        unsigned zero = 0;
        phys_rw(g_base + RS_STATE, &zero, sizeof zero, 1);
        rs_fail();
    }
}

/* Stop new requests first. A pending request still needs BOTH hooks until idle. */
static int rs_prepare(int replacing) {
    struct RS s;
    unsigned zero = 0, busy;
    if (phys_rw(g_base + RS_STATE, &s, sizeof s, 0)) return 0;
    if (!s.enabled && !s.stage && !replacing && rs_site(RS_UNKNOWN) != RS_HOOKED) return 1;
    if (!replacing && g_rs.enabled && s.enabled == g_rs.enabled && s.first == g_rs.first &&
        s.quick_first == g_rs.quick_first && s.quick_last == g_rs.quick_last &&
        s.last == g_rs.last && s.minutes == g_rs.minutes && s.seconds == g_rs.seconds &&
        rs_site(RS_UNKNOWN) == RS_HOOKED) return 1;
    if (phys_rw(g_base + RS_STATE, &zero, 4, 1) ||
        phys_rw(g_base + NPC_S + 0x14, &busy, 4, 0) || busy ||
        phys_rw(g_base + RS_STATE, &s, sizeof s, 0) || s.stage) return 0;
    if (rs_pending(&s)) {
        rs_persist();
        if (phys_rw(g_base + RS_STATE, &s, sizeof s, 0) || rs_pending(&s)) return 0;
    }
    if (rs_site(RS_UNKNOWN) == RS_HOOKED) {
        if (rs_site(RS_ORIGINAL) != RS_ORIGINAL) return 0;
        usleep(300000);
    }
    return 1;
}

static void rs_attach(void) {
    if (!g_rs.enabled || rs_error) return;
    struct RS s;
    if (phys_rw(g_base + RS_STATE, &s, sizeof s, 0)) { rs_fail(); return; }
    if (s.enabled && rs_site(RS_UNKNOWN) == RS_HOOKED) return;
    s = g_rs;
    s.enabled = 0;
    rs_load_cursors(&s);
    if (phys_rw(g_base + RS_STATE, &s, sizeof s, 1) || rs_site(RS_HOOKED) != RS_HOOKED ||
        phys_rw(g_base + RS_STATE, &g_rs.enabled, 4, 1)) { rs_fail(); return; }
    if (g_rs.enabled & RS_TIMER)
        rs_message(0, "Rotating saves ready: slots %u-%u, next %u, interval %u sec, %s",
                   s.first + 1, s.last + 1, s.slot + 1, rs_interval_seconds(&g_rs),
                   rs_five_slots(&s) ? "two recent, three history" : "sequential");
    if (g_rs.enabled & RS_QUICK)
        rs_message(0, "Quick save ready: slots %u-%u, next %u", s.quick_first + 1, s.quick_last + 1, s.quick_slot + 1);
}
