/* Menu language (VI-PATCH tab and the hidden settings rows): /data/vi-patch/lang/<code>.txt
 *
 * The rows' text lives in the names pool of "Unlock hidden settings" (g_names, 6 lines back to back at RVA 0x9ECA400):
 *   u64 count | count x {u32 hash, u32 0, u64 object} | count x object {u64 vtable, u64 string} | vtable | strings
 * The game asks the pool for a text by the joaat hash of its label (vip_no_bloom, vip_no_bloom_desc, ...) and shows the
 * object's string. A language file gives new strings for some labels; build_names_lang() packs them (and the English of
 * every label the file leaves out) into the same string area, points the objects at them and keeps the result as a copy
 * of g_names. patch_game() then checks and writes that copy exactly like the original lines (same rvas, same sizes:
 * nothing outside the pool moves). No file, Language=en, or anything unexpected = the built-in English lines, unchanged.
 *
 * File: UTF-8, one "key=text" per line, '#' starts a comment line. key = the row's label (vip_...) or 0x<hash> for the
 * game's own labels that have no known name. A label the pool does not have is logged and ignored. Use ~n~ for a line
 * break (game text markup). lang/en.txt in the repository lists every key with its English text.
 */
#define LANG_DIR   DIR_ "/lang"
#define NP_RVA     0x9eca400u                  /* names pool start (RVA); VA = 0x400000 + RVA (g_names needs that base) */
#define NP_VA      (0x400000ull + NP_RVA)
#define NP_LINES   8                           /* the pool is 6 lines today; room for a little growth */
#define LANG_MAX   256                         /* translated labels per file */

int sceSystemServiceParamGetInt(int id, int *value);

static struct pline g_names_lang[sizeof g_names / sizeof g_names[0]];
static int g_names_lang_on;                    /* 1 = patch_game() uses g_names_lang instead of g_names */
static char *g_np_hex[NP_LINES];
static struct { uint32_t hash; char *text; } g_lt[LANG_MAX];
static int g_lt_n;

/* the console's language (Settings > System > Language) as a file name; SCE_SYSTEM_SERVICE_PARAM_ID_LANG = 1 */
static const char *sys_lang(void) {
    static const char *const codes[] = {
        "ja", "en-US", "fr", "es", "de", "it", "nl", "pt-PT", "ru", "ko", "zh-Hant", "zh-Hans", "fi", "sv", "da", "no",
        "pl", "pt-BR", "en-GB", "tr", "es-419", "ar", "fr-CA", "cs", "hu", "el", "ro", "th", "vi", "id", "uk",
    };
    int v = -1;
    if (sceSystemServiceParamGetInt(1, &v) < 0 || v < 0 || v >= (int)(sizeof codes / sizeof codes[0])) return NULL;
    return codes[v];
}

static void lang_clear(void) {
    for (int i = 0; i < g_lt_n; i++) free(g_lt[i].text);
    g_lt_n = 0;
}
static const char *lang_text(uint32_t hash, const char *def) {
    for (int i = 0; i < g_lt_n; i++) if (g_lt[i].hash == hash) return g_lt[i].text;
    return def;
}

/* a text the payload writes itself (radio wheel label): the language's one only when the menu uses it too */
static const char *lang_ui(uint32_t hash, const char *def) { return g_names_lang_on ? lang_text(hash, def) : def; }

/* reads LANG_DIR/<code>.txt into g_lt; 0 = file read */
static int lang_read(const char *code) {
    char path[96];
    snprintf(path, sizeof path, LANG_DIR "/%s.txt", code);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char b[1024];
    int line = 0;
    while (fgets(b, sizeof b, f)) {
        line++;
        size_t n = strlen(b);
        if (n == sizeof b - 1 && b[n - 1] != '\n') {                  /* longer than the buffer: skip the rest */
            lg("Language: %s line %d is too long, ignored", code, line);
            while (fgets(b, sizeof b, f) && b[strlen(b) - 1] != '\n') {}
            continue;
        }
        while (n && (b[n - 1] == '\n' || b[n - 1] == '\r')) b[--n] = 0;
        char *k = b;
        if (n >= 3 && (uint8_t)k[0] == 0xEF && (uint8_t)k[1] == 0xBB && (uint8_t)k[2] == 0xBF) k += 3;   /* UTF-8 BOM */
        while (*k == ' ' || *k == '\t') k++;
        char *eq = strchr(k, '=');
        if (*k == '#' || !*k || !eq) continue;
        char *e = eq; *eq = 0;
        while (e > k && (e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
        char *v = eq + 1;
        while (*v == ' ' || *v == '\t') v++;
        for (char *z = v + strlen(v); z > v && (z[-1] == ' ' || z[-1] == '\t'); ) *--z = 0;
        if (!*k || !*v) continue;
        int bad = 0;
        for (const char *p = v; *p; p++) if ((uint8_t)*p < 0x20) bad = 1;
        if (bad) { lg("Language: %s line %d has a control character, ignored", code, line); continue; }
        uint32_t h = (k[0] == '0' && (k[1] == 'x' || k[1] == 'X')) ? (uint32_t)strtoul(k + 2, NULL, 16) : joaat_l(k);
        if (g_lt_n >= LANG_MAX) { lg("Language: more than %d lines in %s, the rest is ignored", LANG_MAX, code); break; }
        int i;
        for (i = 0; i < g_lt_n && g_lt[i].hash != h; i++) {}
        size_t tl = strlen(v) + 1;
        char *t = malloc(tl);
        if (!t) break;
        memcpy(t, v, tl);
        if (i < g_lt_n) free(g_lt[i].text); else g_lt[g_lt_n++].hash = h;   /* a key given twice: the last one wins */
        g_lt[i].text = t;
    }
    fclose(f);
    return 0;
}

static uint64_t np_u64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static void np_set_u64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }

/* builds g_names_lang from g_names + g_lt; 0 = done (g_names_lang_on = 1) */
static int build_names_lang(void) {
    const int nl = sizeof g_names / sizeof g_names[0];
    int li[NP_LINES], n = 0;
    uint32_t size = 0;
    /* the pool lines: from NP_RVA on, each one starting where the last one ended */
    for (uint32_t at = NP_RVA;;) {
        int k = -1;
        for (int i = 0; i < nl; i++) if (g_names[i].rva == at) k = i;
        if (k < 0) break;
        if (n == NP_LINES) { lg("Language: names pool has more than %d lines", NP_LINES); return -1; }
        li[n++] = k; size += g_names[k].n; at += g_names[k].n;
    }
    if (!n || size < 8) { lg("Language: names pool not found in g_names"); return -1; }

    uint8_t *orig = malloc(size), *buf = malloc(size);
    uint32_t *soff = NULL, *slen = NULL;
    uint8_t *use = NULL;
    int ret = -1;
    if (!orig || !buf) goto out;
    for (int j = 0, o = 0; j < n; o += g_names[li[j]].n, j++)
        if (hexb(g_names[li[j]].new_, orig + o, g_names[li[j]].n) != (int)g_names[li[j]].n) { lg("Language: bad pool line"); goto out; }

    /* check the layout before touching anything */
    uint64_t cnt = np_u64(orig);
    if (!cnt || cnt > 4096 || 8 + 16 * cnt > size) { lg("Language: names pool count %llu does not fit", (unsigned long long)cnt); goto out; }
    soff = malloc(cnt * sizeof *soff); slen = malloc(cnt * sizeof *slen); use = malloc(cnt);   /* no calloc import */
    if (!soff || !slen || !use) goto out;
    uint32_t lo = size, meta = 8 + 16 * (uint32_t)cnt;                /* lo = first string byte; meta = end of the rest */
    for (uint64_t i = 0; i < cnt; i++) {
        uint64_t ob = np_u64(orig + 8 + 16 * i + 8) - NP_VA;
        if (ob > size - 16) { lg("Language: object %llu outside the pool", (unsigned long long)i); goto out; }
        uint64_t vt = np_u64(orig + ob) - NP_VA, so = np_u64(orig + ob + 8) - NP_VA;
        uint64_t z = so;
        while (z < size && orig[z]) z++;
        if (so >= size || z == size) { lg("Language: string %llu outside the pool", (unsigned long long)i); goto out; }
        soff[i] = (uint32_t)so; slen[i] = (uint32_t)strlen((const char *)orig + so);
        if (so < lo) lo = (uint32_t)so;
        if (ob + 16 > meta) meta = (uint32_t)ob + 16;
        if (vt < size && vt + 8 > meta) meta = (uint32_t)vt + 8;
    }
    if (meta > lo) { lg("Language: names pool layout not as expected (data %u, strings %u)", meta, lo); goto out; }

    /* which translations to use: all of them, unless the strings no longer fit; then the ones that grow most go first */
    uint32_t room = size - lo, need = 0;
    int found = 0;
    for (uint64_t i = 0; i < cnt; i++) {
        uint32_t h; memcpy(&h, orig + 8 + 16 * i, 4);
        const char *t = lang_text(h, NULL);
        use[i] = t != NULL; found += use[i];
        need += (use[i] ? (uint32_t)strlen(t) : slen[i]) + 1;
    }
    while (need > room) {
        int64_t worst = 0; uint64_t wi = cnt;
        for (uint64_t i = 0; i < cnt; i++) {
            if (!use[i]) continue;
            uint32_t h; memcpy(&h, orig + 8 + 16 * i, 4);
            int64_t grow = (int64_t)strlen(lang_text(h, "")) - (int64_t)slen[i];
            if (grow > worst) { worst = grow; wi = i; }
        }
        if (wi == cnt) { lg("Language: the English strings alone do not fit (%u > %u)", need, room); goto out; }
        uint32_t h; memcpy(&h, orig + 8 + 16 * wi, 4);
        need -= (uint32_t)worst;
        use[wi] = 0; found--;
        lg("Language: no room for %08x, English kept", h);
    }
    for (int i = 0; i < g_lt_n; i++) {                               /* labels the pool does not have */
        uint64_t j;
        for (j = 0; j < cnt; j++) { uint32_t h; memcpy(&h, orig + 8 + 16 * j, 4); if (h == g_lt[i].hash) break; }
        if (j == cnt) lg("Language: label %08x is not in the menu, ignored", g_lt[i].hash);
    }

    /* pack the strings and point the objects at them */
    memcpy(buf, orig, lo);
    memset(buf + lo, 0, size - lo);
    uint32_t at = lo;
    for (uint64_t i = 0; i < cnt; i++) {
        uint32_t h; memcpy(&h, orig + 8 + 16 * i, 4);
        const char *t = use[i] ? lang_text(h, NULL) : (const char *)orig + soff[i];
        size_t l = strlen(t) + 1;
        memcpy(buf + at, t, l);
        np_set_u64(buf + (np_u64(orig + 8 + 16 * i + 8) - NP_VA) + 8, NP_VA + at);
        at += (uint32_t)l;
    }

    /* the copy of g_names with the pool lines as hex again */
    for (int j = 0; j < NP_LINES; j++) { free(g_np_hex[j]); g_np_hex[j] = NULL; }
    memcpy(g_names_lang, g_names, sizeof g_names);
    for (int j = 0, o = 0; j < n; o += g_names[li[j]].n, j++) {
        uint32_t ln = g_names[li[j]].n;
        char *hx = malloc(ln * 2 + 1);
        if (!hx) goto out;
        for (uint32_t b = 0; b < ln; b++) snprintf(hx + b * 2, 3, "%02x", buf[o + b]);
        g_np_hex[j] = hx;
        g_names_lang[li[j]].new_ = hx;
    }
    lg("Language: %d of %llu texts translated, %u of %u string bytes used", found, (unsigned long long)cnt, at - lo, room);
    ret = 0;
out:
    free(orig); free(buf); free(soff); free(slen); free(use);
    return ret;
}

/* reads g_lang (vipatch.txt) and the language file; called after every load_config() */
static void lang_load(void) {
    g_names_lang_on = 0;
    lang_clear();
    const char *code = g_lang, *how = "";
    if (!strcasecmp(code, "auto")) {
        code = sys_lang(); how = " (console language)";
        if (!code) { lg("Language: auto, console language not readable: built-in English"); return; }
    }
    /* <code>.txt, else the language without its region (pt-BR -> pt.txt); none = built-in English */
    char base[24];
    snprintf(base, sizeof base, "%s", code);
    char *dash = strchr(base, '-');
    if (dash) *dash = 0;
    const char *file = !lang_read(code) ? code : (dash && !lang_read(base)) ? base : NULL;
    if (!file) { lg("Language: %s%s, no " LANG_DIR "/%s.txt: built-in English", code, how, code); return; }
    if (!g_lt_n) { lg("Language: %s.txt has no texts: built-in English", file); return; }
    if (!build_names_lang()) { g_names_lang_on = 1; lg("Language: %s%s from %s.txt", code, how, file); }
    else lg("Language: %s.txt not used: built-in English", file);
}

/* the group patch_game() checks and writes: g_names with the language's strings when there is one */
static const struct pgroup *lang_group(const struct pgroup *g, struct pgroup *tmp) {
    if (g->l != g_names || !g_names_lang_on) return g;
    *tmp = *g; tmp->l = g_names_lang;
    return tmp;
}
