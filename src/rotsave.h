/* Payload side of npcstrip/rotsave.c. Only this process touches the filesystem. */
#define RS_DIR DIR_                          /* /data/vi-patch, like vipatch.txt */
#define RS_LOG RS_DIR "/rotsave.log"
#define RS_NEXT RS_DIR "/rotsave.next"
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
    unsigned slot = e[2] + 1;
    switch (e[1]) {
    case RS_VERIFY: rs_verify(e[3]); break;
    case RS_NO_VERIFY: rs_message(1, "No verification for slot %u. Save not requested", slot); break;
    case RS_QUEUED: rs_message(0, "Request %u queued for slot %u", e[3], slot); break;
    case RS_STARTED: rs_message(0, "Request %u started in manual slot %u", e[3], slot); break;
    case RS_WRITE: rs_message(0, "Request %u writing slot %u", e[3], slot); break;
    case RS_SAVED: rs_message(g_rs.debug, "Saved to slot %u", slot); break;
    case RS_OFF: rs_message(1, "Enable autosave in game settings to use rotating saves"); break;
    case RS_BUSY: rs_message(g_rs.debug, "Cannot save: save system busy"); break;
    case RS_UNSAFE: rs_message(g_rs.debug, "Cannot save: player not ready"); break;
    case RS_REJECTED: rs_message(1, "Save request rejected for slot %u", slot); break;
    case RS_LOST: rs_message(1, "Save to slot %u did not start", slot); break;
    case RS_QUEUE_DELAY: rs_message(g_rs.debug, "Slot %u request expired. Waiting for game queue", slot); break;
    case RS_TIMEOUT: rs_message(1, "Expired request for slot %u cleared", slot); break;
    case RS_WRITE_DELAY: rs_message(g_rs.debug, "Still waiting for slot %u. No retries until resolved", slot); break;
    case RS_FAILED: rs_message(1, "Game failed to save to slot %u", slot); break;
    case RS_UNCONFIRMED:
    case RS_PAUSED: rs_message(1, "Slot %u unconfirmed. Rotation paused. Check saves and restart game", slot); break;
    }
}

static unsigned rs_next(void) {
    unsigned next = g_rs.first;
    FILE *f = fopen(RS_NEXT, "r");
    if (f) {
        char buf[32], *end;
        if (fgets(buf, sizeof buf, f)) {
            long n = strtol(buf, &end, 10);
            if ((!*end || *end == '\n') && n >= 1 && n <= 15 &&
                (unsigned)n > g_rs.first && (unsigned)n <= g_rs.last + 1) next = n - 1;
        }
        fclose(f);
    }
    return next;
}

/* Acknowledge the generation, not the NS event: ring overflow or a replacement
 * payload must not lose a successful advance. Retry disk errors once a second. */
static void rs_persist(void) {
    struct RS s;
    if (phys_rw(g_base + RS_STATE, &s, sizeof s, 0) || s.completed == s.persisted ||
        s.slot > 14 || s.stage) return;
    mkdir(RS_DIR, 0777);
    FILE *f = fopen(RS_NEXT ".tmp", "w");
    int ok = f && fprintf(f, "%u\n", s.slot + 1) > 0;
    if (f && fclose(f)) ok = 0;
    if (!ok || rename(RS_NEXT ".tmp", RS_NEXT)) {
        if (!rs_io_error) rs_message(1, "Could not remember next save slot");
        rs_io_error = 1;
        return;
    }
    rs_io_error = 0;
    phys_rw(g_base + RS_STATE + offsetof(struct RS, persisted), &s.completed, 4, 1);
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
    if (!rs_error) rs_message(1, "Rotating saves unavailable: hook or state mismatch");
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
    if (!replacing && g_rs.enabled && s.enabled && s.first == g_rs.first &&
        s.last == g_rs.last && s.minutes == g_rs.minutes && s.seconds == g_rs.seconds &&
        rs_site(RS_UNKNOWN) == RS_HOOKED) return 1;
    if (phys_rw(g_base + RS_STATE, &zero, 4, 1) ||
        phys_rw(g_base + NPC_S + 0x14, &busy, 4, 0) || busy ||
        phys_rw(g_base + RS_STATE, &s, sizeof s, 0) || s.stage) return 0;
    if (s.completed != s.persisted) {
        rs_persist();
        if (phys_rw(g_base + RS_STATE, &s, sizeof s, 0) || s.completed != s.persisted) return 0;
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
    s.slot = rs_next();
    if (phys_rw(g_base + RS_STATE, &s, sizeof s, 1) || rs_site(RS_HOOKED) != RS_HOOKED ||
        phys_rw(g_base + RS_STATE, &g_rs.enabled, 4, 1)) { rs_fail(); return; }
    rs_message(g_rs.debug, "Rotating saves ready: slots %u-%u, next %u, interval %u %s",
               s.first + 1, s.last + 1, s.slot + 1, s.seconds ? s.seconds : s.minutes,
               s.seconds ? "sec" : "min");
}
