#include "toml.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <string.h>

/* A string being built. Nothing on a line is longer than the line, so the room is taken once. */
struct buf {
    char *data;
    size_t len;
    size_t cap;
};

static void buf_init(struct buf *b, const char *line)
{
    b->cap = strcspn(line, "\n") + 1;
    b->len = 0;
    b->data = calloc(b->cap, 1);
}

static bool buf_put(struct buf *b, char c)
{
    if (b->data == NULL || b->len + 1 >= b->cap) {
        return false;
    }
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
    return true;
}

static bool fail(struct toml_doc *doc, size_t line, const char *what)
{
    (void)snprintf(doc->error, sizeof doc->error, "line %zu: %s", line, what);
    return false;
}

static const char *skip_blank(const char *p)
{
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    return p;
}

static bool bare_char(char c)
{
    return isalnum((unsigned char)c) != 0 || c == '_' || c == '-';
}

/* One key or table-name part at *pp: bare or quoted. NULL when there is none. */
static char *read_name(const char **pp)
{
    const char *p = *pp;
    struct buf b;
    buf_init(&b, p);
    if (*p == '"' || *p == '\'') {
        char quote = *p++;
        while (*p != quote) {
            if (*p == '\0' || *p == '\n') {
                free(b.data);
                return NULL;
            }
            if (quote == '"' && *p == '\\' && (p[1] == '"' || p[1] == '\\')) {
                p++;
            }
            if (!buf_put(&b, *p++)) {
                free(b.data);
                return NULL;
            }
        }
        p++;
    } else {
        if (!bare_char(*p)) {
            free(b.data);
            return NULL;
        }
        while (bare_char(*p)) {
            if (!buf_put(&b, *p++)) {
                free(b.data);
                return NULL;
            }
        }
    }
    *pp = p;
    return b.data;
}

/* What may follow a value or a header on its line: blanks, then a comment or the end. */
static bool line_ends(const char *p)
{
    p = skip_blank(p);
    return *p == '\0' || *p == '\n' || *p == '#' || (*p == '\r' && (p[1] == '\n' || p[1] == '\0'));
}

static bool add_table(struct toml_doc *doc, const char *name)
{
    char **t = realloc(doc->tables, (doc->table_count + 1) * sizeof *t);
    if (t == NULL) {
        return false;
    }
    doc->tables = t;
    doc->tables[doc->table_count] = strdup(name);
    if (doc->tables[doc->table_count] == NULL) {
        return false;
    }
    doc->table_count++;
    return true;
}

/* Takes the key: it belongs to the new item, or is freed when there is no room for one. */
static struct toml_item *add_item(struct toml_doc *doc, const char *table, char *key)
{
    char *table_copy = strdup(table);
    struct toml_item *it = realloc(doc->items, (doc->count + 1) * sizeof *it);
    if (it != NULL) {
        doc->items = it;
    }
    if (it == NULL || table_copy == NULL) {
        free(table_copy);
        free(key);
        return NULL;
    }
    it = &doc->items[doc->count];
    memset(it, 0, sizeof *it);
    it->table = table_copy;
    it->key = key;
    doc->count++;
    return it;
}

/* [a.b."c d"] -> "a.b.c d" in *out. */
static bool read_header(const char **pp, char **out)
{
    const char *p = *pp + 1;
    struct buf b;
    buf_init(&b, p);
    for (;;) {
        p = skip_blank(p);
        char *part = read_name(&p);
        if (part == NULL) {
            free(b.data);
            return false;
        }
        bool ok = true;
        for (const char *c = part; ok && *c != '\0'; c++) {
            ok = buf_put(&b, *c);
        }
        free(part);
        p = skip_blank(p);
        if (ok && *p == '.') {
            ok = buf_put(&b, '.');
            p++;
            if (ok) {
                continue;
            }
        }
        if (!ok || *p != ']') {
            free(b.data);
            return false;
        }
        break;
    }
    *pp = p + 1;
    *out = b.data;
    return *out != NULL;
}

static bool read_string(const char **pp, char **out)
{
    const char *p = *pp;
    char quote = *p++;
    struct buf b;
    if (p[0] == quote && p[1] == quote) {
        return false; /* multi-line strings are not supported */
    }
    buf_init(&b, p);
    while (*p != quote) {
        char c = *p;
        if (c == '\0' || c == '\n') {
            free(b.data);
            return false;
        }
        if (quote == '"' && c == '\\') {
            p++;
            switch (*p) {
            case '"':
                c = '"';
                break;
            case '\\':
                c = '\\';
                break;
            case 'n':
                c = '\n';
                break;
            case 't':
                c = '\t';
                break;
            default:
                free(b.data);
                return false;
            }
        }
        if (!buf_put(&b, c)) {
            free(b.data);
            return false;
        }
        p++;
    }
    *pp = p + 1;
    *out = b.data;
    return *out != NULL;
}

static bool read_number(const char **pp, double *out)
{
    char text[64];
    size_t n = 0;
    const char *p = *pp;
    while (isalnum((unsigned char)*p) != 0 || *p == '+' || *p == '-' || *p == '.' || *p == '_') {
        if (*p != '_') {
            if (n + 1 >= sizeof text) {
                return false;
            }
            text[n++] = *p;
        }
        p++;
    }
    text[n] = '\0';
    /* decimal only: strtod alone would also take hex, "inf", "nan" */
    for (size_t i = 0; i < n; i++) {
        if (strchr("0123456789+-.eE", text[i]) == NULL) {
            return false;
        }
    }
    if (n == 0) {
        return false;
    }
    char *end = NULL;
    errno = 0;
    double v = strtod(text, &end);
    if (errno != 0 || end == text || *end != '\0') {
        return false;
    }
    *pp = p;
    *out = v;
    return true;
}

bool toml_parse(const char *text, struct toml_doc *doc)
{
    memset(doc, 0, sizeof *doc);
    char *table = strdup("");
    if (table == NULL) {
        return fail(doc, 0, "out of memory");
    }
    size_t line = 0;
    const char *p = text;
    bool ok = true;
    while (ok && *p != '\0') {
        line++;
        p = skip_blank(p);
        if (*p == '[') {
            char *name = NULL;
            if (p[1] == '[') {
                ok = fail(doc, line, "arrays of tables are not supported");
            } else if (!read_header(&p, &name) || !line_ends(p)) {
                free(name);
                ok = fail(doc, line, "bad table header");
            } else {
                free(table);
                table = name;
                if (!add_table(doc, table)) {
                    ok = fail(doc, line, "out of memory");
                }
            }
        } else if (*p != '#' && *p != '\n' && *p != '\r' && *p != '\0') {
            char *key = read_name(&p);
            p = skip_blank(p);
            if (key == NULL || *p != '=') {
                free(key);
                ok = fail(doc, line, *p == '.' ? "dotted keys are not supported" : "expected key = value");
            } else {
                p = skip_blank(p + 1);
                if (toml_get(doc, table, key) != NULL) {
                    free(key);
                    ok = fail(doc, line, "key defined twice");
                } else {
                    struct toml_item *it = add_item(doc, table, key);
                    if (it == NULL) {
                        ok = fail(doc, line, "out of memory");
                    } else if (*p == '"' || *p == '\'') {
                        it->type = TOML_STRING;
                        ok = read_string(&p, &it->str) && line_ends(p);
                        if (!ok) {
                            (void)fail(doc, line, "bad or unsupported string");
                        }
                    } else if (strncmp(p, "true", 4) == 0 && line_ends(p + 4)) {
                        it->type = TOML_BOOL;
                        it->boolean = true;
                        p += 4;
                    } else if (strncmp(p, "false", 5) == 0 && line_ends(p + 5)) {
                        it->type = TOML_BOOL;
                        it->boolean = false;
                        p += 5;
                    } else if (*p == '[' || *p == '{') {
                        ok = fail(doc, line, "arrays and inline tables are not supported");
                    } else {
                        it->type = TOML_NUMBER;
                        ok = read_number(&p, &it->num) && line_ends(p);
                        if (!ok) {
                            (void)fail(doc, line, "bad or unsupported value");
                        }
                    }
                }
            }
        }
        if (ok) {
            while (*p != '\0' && *p != '\n') {
                p++;
            }
            if (*p == '\n') {
                p++;
            }
        }
    }
    free(table);
    return ok;
}

bool toml_load(const char *path, struct toml_doc *doc)
{
    memset(doc, 0, sizeof *doc);
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        (void)snprintf(doc->error, sizeof doc->error, "%s", strerror(errno));
        return false;
    }
    /* a configuration file is small: anything past the limit is not one */
    enum { LIMIT = 1 << 20 };
    char *text = malloc(LIMIT + 1);
    if (text == NULL) {
        (void)fclose(f);
        (void)snprintf(doc->error, sizeof doc->error, "out of memory");
        return false;
    }
    size_t got = fread(text, 1, LIMIT + 1, f);
    bool whole = got <= LIMIT && ferror(f) == 0;
    (void)fclose(f);
    if (!whole || memchr(text, '\0', got) != NULL) {
        free(text);
        (void)snprintf(doc->error, sizeof doc->error, "cannot read the file as text");
        return false;
    }
    text[got] = '\0';
    bool ok;
    ok = toml_parse(text, doc);
    free(text);
    return ok;
}

void toml_free(struct toml_doc *doc)
{
    for (size_t i = 0; i < doc->count; i++) {
        free(doc->items[i].table);
        free(doc->items[i].key);
        free(doc->items[i].str);
    }
    free(doc->items);
    for (size_t i = 0; i < doc->table_count; i++) {
        free(doc->tables[i]);
    }
    free(doc->tables);
    doc->items = NULL;
    doc->tables = NULL;
    doc->count = doc->table_count = 0;
}

const struct toml_item *toml_get(const struct toml_doc *doc, const char *table, const char *key)
{
    for (size_t i = 0; i < doc->count; i++) {
        if (strcmp(doc->items[i].table, table) == 0 && strcmp(doc->items[i].key, key) == 0) {
            return &doc->items[i];
        }
    }
    return NULL;
}

bool toml_has_table(const struct toml_doc *doc, const char *table)
{
    for (size_t i = 0; i < doc->table_count; i++) {
        if (strcmp(doc->tables[i], table) == 0) {
            return true;
        }
    }
    return false;
}
