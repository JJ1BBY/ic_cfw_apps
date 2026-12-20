/* SDK: settings a module changes at run time and keeps on the SD card,
 * MIT. The module's [[settings]] in
 * module.toml are the defaults (the harness generates the table and the
 * module's ic_setting_* functions, which call these); the file
 * C:\IC-705\<NAME>.SET ("key=value" lines) overrides them when the module
 * calls ic_settings_load(). Nothing is written to the radio's EEPROM. */
#include <stdint.h>
#include "ic705.h"
#include "ic_settings.h"

static int streq(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static void defaults(struct ic__settings *s)
{
    for (uint32_t i = 0; i < s->n; i++) {
        s->ival[i] = s->defs[i].def;
        char *d = s->sval + i * IC__SET_STR_MAX;
        const char *f = s->defs[i].defstr ? s->defs[i].defstr : "";
        uint32_t k = 0;
        for (; f[k] && k < IC__SET_STR_MAX - 1u; k++) d[k] = f[k];
        d[k] = 0;
    }
    s->ready = 1;
}

static int find(struct ic__settings *s, const char *key)
{
    if (!s->ready)
        defaults(s);
    for (uint32_t i = 0; i < s->n; i++)
        if (streq(s->defs[i].key, key))
            return (int)i;
    return -1;
}

int32_t ic__setting_int(struct ic__settings *s, const char *key)
{
    int i = find(s, key);
    return i < 0 ? 0 : s->ival[i];
}

const char *ic__setting_str(struct ic__settings *s, const char *key)
{
    int i = find(s, key);
    return i < 0 ? "" : s->sval + (uint32_t)i * IC__SET_STR_MAX;
}

/* a value given as text (as in the file): checked against the setting's type
 * and range; 1 = taken, 0 = refused (nothing changes) */
int ic__setting_set(struct ic__settings *s, const char *key, const char *t)
{
    int i = find(s, key);
    if (i < 0 || !t)
        return 0;
    const struct ic__setting_def *d = &s->defs[i];
    if (d->type == IC__SET_STR) {
        uint32_t n = 0;
        while (t[n]) {
            char c = t[n];
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
                  || c == ' ' || c == '/' || c == '.' || c == '+' || c == '-'))
                return 0;
            n++;
        }
        if (n > (uint32_t)d->max || n >= IC__SET_STR_MAX)
            return 0;
        char *v = s->sval + (uint32_t)i * IC__SET_STR_MAX;
        for (uint32_t k = 0; k <= n; k++) v[k] = t[k];
        return 1;
    }
    if (d->type == IC__SET_ENUM) {
        for (uint32_t c = 0; c < d->nchoices; c++)
            if (streq(d->choices[c], t)) {
                s->ival[i] = (int32_t)c;
                return 1;
            }
        return 0;
    }
    if (d->type == IC__SET_BOOL) {
        if (streq(t, "true") || streq(t, "1")) { s->ival[i] = 1; return 1; }
        if (streq(t, "false") || streq(t, "0")) { s->ival[i] = 0; return 1; }
        return 0;
    }
    int32_t v = 0, sign = 1;
    const char *p = t;
    if (*p == '-' || *p == '+') sign = *p++ == '-' ? -1 : 1;
    if (!*p) return 0;
    while (*p) {
        if (*p < '0' || *p > '9' || v > 100000000) return 0;
        v = v * 10 + (*p++ - '0');
    }
    v *= sign;
    if (v < d->min || v > d->max)
        return 0;
    s->ival[i] = v;
    return 1;
}

/* the value as text (bool: true/false, enum: its choice key); its length, -1 unknown */
int ic__setting_text(struct ic__settings *s, const char *key, char *out, uint32_t size)
{
    int i = find(s, key);
    if (i < 0 || size == 0)
        return -1;
    const struct ic__setting_def *d = &s->defs[i];
    char tmp[16];
    const char *src = tmp;
    if (d->type == IC__SET_STR) {
        src = s->sval + (uint32_t)i * IC__SET_STR_MAX;
    } else if (d->type == IC__SET_ENUM) {
        src = (uint32_t)s->ival[i] < d->nchoices ? d->choices[s->ival[i]] : "";
    } else if (d->type == IC__SET_BOOL) {
        src = s->ival[i] ? "true" : "false";
    } else {
        int32_t v = s->ival[i];
        uint32_t a = (uint32_t)(v < 0 ? -v : v), n = 0;
        char r[12];
        do { r[n++] = (char)('0' + a % 10u); a /= 10u; } while (a);
        uint32_t k = 0;
        if (v < 0) tmp[k++] = '-';
        while (n) tmp[k++] = r[--n];
        tmp[k] = 0;
    }
    uint32_t k = 0;
    for (; src[k] && k < size - 1u; k++) out[k] = src[k];
    out[k] = 0;
    return (int)k;
}

/* worker thread: read the file, if any; 0 = none, else the number of lines taken */
int ic__settings_load(struct ic__settings *s)
{
    if (!s->ready)
        defaults(s);
    int f = ic_file_open(s->file, 0);
    if (f < 0)
        return 0;
    char buf[64], line[96];
    uint32_t n = 0;
    int taken = 0, skip = 0;
    for (;;) {
        int r = ic_file_read(f, buf, sizeof buf);
        int last = r <= 0;                           /* the end: one more '\n' ends a last line */
        int cnt = last ? 1 : r;
        for (int k = 0; k < cnt; k++) {
            char c = last ? '\n' : buf[k];
            if (c == '\r')
                continue;
            if (c != '\n') {
                if (n < sizeof line - 1u)
                    line[n++] = c;
                else
                    skip = 1;                        /* too long: not ours */
                continue;
            }
            line[n] = 0;
            uint32_t e = 0;
            while (line[e] && line[e] != '=') e++;
            if (!skip && line[e] == '=') {
                line[e] = 0;
                taken += ic__setting_set(s, line, line + e + 1);
            }
            n = 0;
            skip = 0;
        }
        if (last)
            break;
    }
    ic_file_close(f);
    return taken;
}

/* worker thread: write every setting; 1 = written */
int ic__settings_save(struct ic__settings *s)
{
    if (!s->ready)
        defaults(s);
    ic_file_delete(s->file);
    int f = ic_file_open(s->file, 1);
    if (f < 0)
        return 0;
    int ok = 1;
    for (uint32_t i = 0; i < s->n && ok; i++) {
        char line[96], v[IC__SET_STR_MAX];
        uint32_t k = 0;
        for (const char *p = s->defs[i].key; *p && k < 40u; p++) line[k++] = *p;
        line[k++] = '=';
        ic__setting_text(s, s->defs[i].key, v, sizeof v);
        for (const char *p = v; *p; p++) line[k++] = *p;
        line[k++] = '\r';
        line[k++] = '\n';
        ok = ic_file_write(f, line, k) == (int)k;
    }
    return ic_file_close(f) == 0 && ok;
}
