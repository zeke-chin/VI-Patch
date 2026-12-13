/* VI-Patch NPC no clothing (fork-only mod, not for upstream). Runs in the game, in the payload's own memory block.
 *
 * R3 + D-pad Up: the person nearest to the player (pool 3, within NS_RANGE m) loses its clothes; the same combo near
 * a person we undressed puts its clothes back (the pieces it wore are kept in NS.looks, 8 people at most).
 *
 * Entry: the payload points site 0x6C7C1FB (`lea rdi, script lock` / `call 0x1050` in the script native at
 * 0x6C7C1D0, the player's coords, called by the scripts every frame; the same site as "No clothing") at npc_entry.
 * npc_entry runs npc_tick(), then goes on where the site went before (NS.cont): the original call (NS.cont_call = 1:
 * push the return address, jump to 0x1050) or another mod's cave that starts with that call ("No clothing").
 * The script lock is not held there: npc_tick takes it itself around the game calls, like the game's own code.
 *
 * The outfit calls are the ones of OnlyMoisties' gta6-menu-base (Gta6More.cpp PrepareOutfit / StepOutfit /
 * CaptureLook), written again here in C for the own block: capture mode 0 = the ped's base layer without clothes,
 * mode 2 = the pieces it wears; finalize + stream, then apply to the ped when the stream callback fires.
 *
 * Freestanding: no libc, no globals (state lives in NS at NS_S, written by the payload too), game addresses are
 * link.ld symbols reached rip-relative (the image is linked at its RVA, like gyro/).
 */
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long long u64;
#define H __attribute__((visibility("hidden")))

struct Piece { u32 key, arg; };
struct F32 { u64 a, b, c, d; };                       /* the game's 32-byte functor, passed by value */
struct Look { u32 handle, state, n, _p; struct Piece p[64]; };   /* state 1 = undressed by us */

#define NS_MAGIC 0x5343504Eu                          /* "NPCS": the payload wrote the fields below */
#define NS_EVN   16
struct NS {                                           /* NS_S (own block), 0x2000 B reserved */
    u32 magic;      /* +00 payload */
    u32 on;         /* +04 payload: 1 = combo active */
    u64 cont;       /* +08 payload: where the site went before (absolute) */
    u32 cont_call;  /* +10 payload: 1 = it was the call (push NS.ret first) */
    u32 busy;       /* +14 */
    u64 ret;        /* +18 payload: site + 5 (absolute) */
    u64 tsc_ms;     /* +20 payload: rdtsc ticks per ms */
    u32 calls;      /* +28 */
    u32 prev;       /* +2C combo held last time */
    u32 pending;    /* +30 1 = a look is streaming */
    u32 h;          /* +34 its request handle */
    u32 target;     /* +38 ped handle it goes to */
    u32 what;       /* +3C 1 = undress, 2 = dress */
    u64 t0;         /* +40 rdtsc at finalize */
    u32 cbwhich;    /* +48 */
    u32 cbhandle;   /* +4C */
    u32 ctxA, ctxB; /* +50 */
    u32 evseq;      /* +58 events written */
    u32 nextlook;   /* +5C */
    u32 ev[NS_EVN][4];   /* +60 {seq, code, a, b} */
    struct Look looks[8];/* +160 */
};
enum { EV_UNDRESS = 1, EV_DRESS, EV_NOPED, EV_NOSLOT, EV_CAPFAIL, EV_FINFAIL, EV_APPLIED, EV_TIMEOUT, EV_GONE, EV_BUSY };

extern struct NS NS_S H;
extern u8 G_PAD0[] H;                                 /* pad 0, held bits u32 +0x30 (R3 0x400, Up 0x1000) */
extern u8 G_SCRIPTLOCK[] H, G_OUTFITLOCK[] H, G_OUTFITSLOTS[] H;
extern u32 G_OUTFITINVALID H;
extern u8 *G_PLAYERPED H;
extern u8 *G_POOLS[] H;
extern u64 G_PIECEDB H;
extern u8 *G_PIECETAB H;
extern u16 G_PIECETABN H;
extern void G_LOCK(void *) H;
extern void G_UNLOCK(void *) H;
extern void G_NEWREQ(u32 *, u8 *, u8) H;
extern void G_RELEASE(u32) H;
extern u8 G_CAPTURE(void *, u32, int) H;
extern void G_SETFLAG(void *, u32, u8) H;
extern u8 G_REMOVECAT(u32 *, u32, void *) H;
extern u8 G_ADDPIECE(const u32 *, u32, u8, u8) H;
extern u32 G_FINALIZE(u32, u32, struct F32, struct F32) H;
extern u32 G_APPLY(void *, u32, struct F32, struct F32) H;
extern u8 *G_COMP32(u32) H;
extern void G_APPPOST(void *) H;
extern u8 *G_PIECEFIND(u64, u32) H;
extern u32 G_DEFAULTVAR(u32) H;
extern u8 G_FCOPY4[] H, G_FNOP[] H;

#define COMBO    0x1400u                              /* R3 + D-pad Up */
#define NS_RANGE 20.0f                                /* metres */

static inline u64 rdtsc(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
static u64 ms_since(u64 t0) { u64 k = NS_S.tsc_ms ? NS_S.tsc_ms : 1600000; return (rdtsc() - t0) / k; }

static void ev(u32 code, u32 a, u32 b) {
    struct NS *s = &NS_S;
    u32 i = s->evseq % NS_EVN;
    s->ev[i][1] = code; s->ev[i][2] = a; s->ev[i][3] = b;
    __atomic_store_n(&s->ev[i][0], s->evseq + 1, __ATOMIC_RELEASE);
    __atomic_store_n(&s->evseq, s->evseq + 1, __ATOMIC_RELEASE);
}

/* ---- entities */
static u8 *pool_obj(int type, u32 i) {
    u8 *pool = G_POOLS[type];
    if (!pool) return 0;
    u8 *base = *(u8 **)pool;
    u32 stride = *(u32 *)(pool + 8), cap = *(u32 *)(pool + 0xC);
    u32 *gen = *(u32 **)(pool + 0x20), mask = *(u32 *)(pool + 0x28);
    if (!base || !gen || i >= cap || (mask & ~gen[i])) return 0;
    return base + (u64)i * stride;
}
static u8 *ped_by_handle(u32 h) {
    if (((h >> 17) & 0x1F) != 3) return 0;
    u8 *e = pool_obj(3, h & 0x1FFFF);
    return e && *(u32 *)(e + 0x9C) == h ? e : 0;
}
static void pos(u8 *e, float *p) {
    p[0] = *(float *)(e + 0x70) + 32.0f * *(short *)(e + 0x7C);
    p[1] = *(float *)(e + 0x74) + 32.0f * *(short *)(e + 0x7E);
    p[2] = *(float *)(e + 0x78);
}
static u8 *nearest_ped(u8 *me) {
    u8 *pool = G_POOLS[3], *best = 0;
    if (!pool) return 0;
    u32 cap = *(u32 *)(pool + 0xC);
    float a[3], b[3], bestd = NS_RANGE * NS_RANGE;
    pos(me, a);
    for (u32 i = 0; i < cap && i < 0x20000; i++) {
        u8 *e = pool_obj(3, i);
        if (!e || e == me) continue;
        pos(e, b);
        float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2], d = dx * dx + dy * dy + dz * dz;
        if (d < bestd) { bestd = d; best = e; }
    }
    return best;
}

/* ---- outfit requests (gta6-menu-base Gta6More.cpp) */
static u8 *slot(u32 h) { return G_OUTFITSLOTS + 8 + (u64)(h & 0xFFFF) * 0x80; }
static int slot_ok(u32 h) { return (h & 0xFFFF) < *(u32 *)(G_OUTFITSLOTS + 4) && *(u16 *)(slot(h) + 0x78) == (h >> 16); }
static u32 new_req(void) {
    u32 h = 0; u8 reused = 0;
    G_NEWREQ(&h, &reused, 2);
    if (h == G_OUTFITINVALID) return 0xFFFFFFFFu;
    G_LOCK(G_OUTFITLOCK);
    int open = slot_ok(h) && !slot(h)[0x7C];
    if (open) slot(h)[0x7B] = 1;
    G_UNLOCK(G_OUTFITLOCK);
    if (!open) { G_RELEASE(h); return 0xFFFFFFFFu; }
    return h;
}
static u32 piece_cat(u32 key) { u8 *r = G_PIECEFIND(G_PIECEDB, key); return r ? *(u32 *)(r + 0x18) : 0; }
static int body_cat(u32 cat) {                       /* PersistentCategory: a body layer category (skin, hair, ...) */
    u8 *t = G_PIECETAB; u16 n = G_PIECETABN;
    if (!t) return 0;
    for (u16 i = 0; i < n; i++) if (*(u32 *)(t + 40 * i) == cat) return t[40 * i + 0x20] != 0;
    return 0;
}
/* the pieces ped wears (mode 2 capture), 0..64; -1 = no slot / not readable */
static int capture_look(u8 *ped, struct Look *L) {
    u32 h = new_req();
    if (h == 0xFFFFFFFFu) return -1;
    int n = -1;
    G_LOCK(G_SCRIPTLOCK);
    if (G_CAPTURE(ped, h, 2)) {
        G_LOCK(G_OUTFITLOCK);
        if (slot_ok(h)) {
            u8 *S = slot(h);
            u32 c = *(u32 *)(S + 0x4C);
            const struct Piece *list = *(const struct Piece **)(S + 0x50);
            n = 0;
            if (list && c && c <= 256) for (u32 i = 0; i < c && n < 64; i++) if (list[i].key) L->p[n++] = list[i];
        }
        G_UNLOCK(G_OUTFITLOCK);
    }
    G_UNLOCK(G_SCRIPTLOCK);
    G_RELEASE(h);
    return n;
}

__attribute__((used)) static void on_a(void *p) { NS_S.cbhandle = p ? *(u32 *)p : 0xFFFFFFFEu; __atomic_store_n(&NS_S.cbwhich, 1, __ATOMIC_RELEASE); }
__attribute__((used)) static void on_b(void *p) { NS_S.cbhandle = p ? *(u32 *)p : 0xFFFFFFFEu; __atomic_store_n(&NS_S.cbwhich, 2, __ATOMIC_RELEASE); }

/* PrepareOutfit(h, ped, mode 0, ped, add): base layer of ped (no clothes) + the add pieces, finalize + stream */
static int prepare(u8 *ped, const struct Look *add, u32 what) {
    struct NS *s = &NS_S;
    u32 h = new_req();
    if (h == 0xFFFFFFFFu) { ev(EV_NOSLOT, what, 0); return -1; }
    u32 th = *(u32 *)(ped + 0x9C);
    G_SETFLAG(ped, 1041, 0);
    G_LOCK(G_SCRIPTLOCK);
    u8 cap = G_CAPTURE(ped, h, 0);
    int added = 0, nadd = add ? (int)add->n : 0;
    for (int i = 0; cap && i < nadd; i++) {          /* the look has its own body pieces: drop the base layer's */
        u32 cat = piece_cat(add->p[i].key);
        if (cat && body_cat(cat)) { u32 hh = h; G_REMOVECAT(&hh, cat, 0); }
    }
    for (int i = 0; cap && i < nadd; i++) {
        u32 p[2] = { add->p[i].key, add->p[i].arg };
        if (!p[1]) p[1] = G_DEFAULTVAR(p[0]);
        if (G_ADDPIECE(p, h, 0, 0)) added++;
    }
    u32 ok = 0;
    if (cap && (!nadd || added)) {
        s->cbwhich = 0; s->cbhandle = 0; s->ctxA = h; s->ctxB = h;
        struct F32 a = { (u64)&s->ctxA, (u64)&on_a, (u64)G_FCOPY4, (u64)G_FNOP };
        struct F32 b = { (u64)&s->ctxB, (u64)&on_b, (u64)G_FCOPY4, (u64)G_FNOP };
        ok = G_FINALIZE(h, 1, a, b) & 0xFF;
    }
    G_UNLOCK(G_SCRIPTLOCK);
    if (!cap || !ok || (nadd && !added)) { G_RELEASE(h); ev(cap ? EV_FINFAIL : EV_CAPFAIL, what, (u32)added); return -1; }
    s->h = h; s->target = th; s->what = what; s->t0 = rdtsc();
    __atomic_store_n(&s->pending, 1, __ATOMIC_RELEASE);
    return 0;
}

/* StepOutfit: apply when the stream callback fired (or the slot is ready after 3 s); give up after 8 s */
static void step(void) {
    struct NS *s = &NS_S;
    u32 h = s->h;
    u64 ms = ms_since(s->t0);
    G_LOCK(G_OUTFITLOCK);
    int ready = slot_ok(h) && slot(h)[0x7C] && slot(h)[0x7D];
    G_UNLOCK(G_OUTFITLOCK);
    u32 which = __atomic_load_n(&s->cbwhich, __ATOMIC_ACQUIRE), cbh = s->cbhandle;
    int go = (which && (cbh == h || cbh == 0xFFFFFFFEu)) || (ms > 3000 && ready);
    if (!go) {
        if (ms > 8000) { G_RELEASE(h); s->pending = 0; ev(EV_TIMEOUT, s->what, (u32)ready); }
        return;
    }
    s->pending = 0;
    u8 *ped = ped_by_handle(s->target);
    if (!ped) { G_RELEASE(h); ev(EV_GONE, s->what, 0); return; }
    struct F32 z = { 0, 0, 0, 0 };
    G_LOCK(G_SCRIPTLOCK);
    u8 applied = (u8)G_APPLY(ped, h, z, z);
    if (applied) { u8 *pc = G_COMP32(s->target); if (pc) G_APPPOST(pc); }
    G_UNLOCK(G_SCRIPTLOCK);
    G_RELEASE(h);
    ev(EV_APPLIED, s->what, applied);
}

static void act(void) {
    struct NS *s = &NS_S;
    u8 *me = G_PLAYERPED;
    if (!me) return;
    u8 *t = nearest_ped(me);
    if (!t) { ev(EV_NOPED, 0, 0); return; }
    u32 th = *(u32 *)(t + 0x9C);
    struct Look *L = 0;
    for (int i = 0; i < 8; i++) if (s->looks[i].handle == th) L = &s->looks[i];
    if (L && L->state == 1) {                        /* ours, undressed: clothes back on */
        if (!L->n) { L->state = 0; ev(EV_CAPFAIL, 2, 0); return; }   /* its pieces were not readable: nothing to put back */
        if (!prepare(t, L, 2)) { L->state = 0; ev(EV_DRESS, th, L->n); }
        return;
    }
    if (!L) { L = &s->looks[s->nextlook % 8]; s->nextlook++; }
    int n = capture_look(t, L);
    L->handle = th; L->n = n > 0 ? (u32)n : 0; L->state = 0;
    if (!prepare(t, 0, 1)) { L->state = 1; ev(EV_UNDRESS, th, L->n); }
}

H void npc_tick(void) {
    struct NS *s = &NS_S;
    if (s->magic != NS_MAGIC) return;
    if (__atomic_exchange_n(&s->busy, 1, __ATOMIC_ACQUIRE)) return;   /* one script thread at a time */
    s->calls++;
    u32 combo = (*(volatile u32 *)(G_PAD0 + 0x30) & COMBO) == COMBO;
    int edge = combo && !s->prev;
    s->prev = combo;
    if (s->pending) { step(); if (edge) ev(EV_BUSY, 0, 0); }
    else if (edge && s->on) act();
    __atomic_store_n(&s->busy, 0, __ATOMIC_RELEASE);
}

/* the site jumps here: rdi = the script lock (the original call's argument), rsp 16-aligned, nothing else live */
__asm__(
    ".section .text.entry,\"ax\"\n"
    ".globl npc_entry\n"
    "npc_entry:\n"
    "    push %rdi\n"
    "    push %rbp\n"
    "    mov %rsp, %rbp\n"
    "    and $-16, %rsp\n"
    "    call npc_tick\n"
    "    mov %rbp, %rsp\n"
    "    pop %rbp\n"
    "    pop %rdi\n"
    "    cmpl $0, NS_S+0x10(%rip)\n"
    "    je 1f\n"
    "    pushq NS_S+0x18(%rip)\n"
    "1:  jmp *NS_S+0x8(%rip)\n"
    ".previous\n");

/* clang may emit these for struct copies */
H void *memset(void *d, int c, unsigned long n) { u8 *p = d; while (n--) *p++ = (u8)c; return d; }
H void *memcpy(void *d, const void *s, unsigned long n) { u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d; }
