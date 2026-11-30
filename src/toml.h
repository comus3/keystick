/* toml: the small part of TOML the configuration files use. Pure.
 *
 * Understood: comments, [table] and [dotted.table] headers (bare or quoted parts), key = value
 * with bare or quoted keys, basic "strings" (escapes \" \\ \n \t), literal 'strings', integers,
 * floats, true / false. Anything else (arrays, inline tables, dates, multi-line strings, dotted
 * keys) is an error that names the line: a file is never half understood. */
#ifndef KS_TOML_H
#define KS_TOML_H

#include <stdbool.h>
#include <stddef.h>

enum toml_type { TOML_STRING, TOML_NUMBER, TOML_BOOL };

struct toml_item {
    char *table; /* "" for the top of the file, "shape.lx" for [shape.lx] */
    char *key;
    enum toml_type type;
    char *str;   /* TOML_STRING */
    double num;  /* TOML_NUMBER */
    bool boolean; /* TOML_BOOL */
};

struct toml_doc {
    struct toml_item *items;
    size_t count;
    char **tables; /* every [header] seen, in order (a table may be empty) */
    size_t table_count;
    char error[160]; /* "line N: ..." after a failed parse */
};

/* false on a syntax error or an unsupported construct (doc->error says which). The document
 * must be freed either way. */
bool toml_parse(const char *text, struct toml_doc *doc);
/* Reads a whole file; false with doc->error when it cannot be read or parsed. */
bool toml_load(const char *path, struct toml_doc *doc);
void toml_free(struct toml_doc *doc);

const struct toml_item *toml_get(const struct toml_doc *doc, const char *table, const char *key);
bool toml_has_table(const struct toml_doc *doc, const char *table);

#endif
