#include <string.h>

#include "check.h"
#include "toml.h"

static void test_values(void)
{
    struct toml_doc d;
    CHECK(toml_parse("# top\nname = \"Driving\"   # trailing\n"
                     "n = 3\nf = -0.25\ne = 1e3\nbig = 1_000\nyes = true\nno = false\n"
                     "lit = 'a\\b'\nesc = \"a\\\"b\\\\c\\n\"\n"
                     "[analog]\na = \"lx-\"\n\n[shape.lx]\ngamma = 1.3\n"
                     "[games]\n\"steam:12 x\" = \"drive\"\n[\"odd name\".sub]\nk = 1\n",
                     &d));
    CHECK(d.error[0] == '\0');
    const struct toml_item *it = toml_get(&d, "", "name");
    CHECK(it != NULL && it->type == TOML_STRING && strcmp(it->str, "Driving") == 0);
    it = toml_get(&d, "", "n");
    CHECK(it != NULL && it->type == TOML_NUMBER && it->num == 3.0);
    it = toml_get(&d, "", "f");
    CHECK(it != NULL && it->num == -0.25);
    it = toml_get(&d, "", "e");
    CHECK(it != NULL && it->num == 1000.0);
    it = toml_get(&d, "", "big");
    CHECK(it != NULL && it->num == 1000.0);
    it = toml_get(&d, "", "yes");
    CHECK(it != NULL && it->type == TOML_BOOL && it->boolean);
    it = toml_get(&d, "", "no");
    CHECK(it != NULL && it->type == TOML_BOOL && !it->boolean);
    it = toml_get(&d, "", "lit");
    CHECK(it != NULL && strcmp(it->str, "a\\b") == 0);
    it = toml_get(&d, "", "esc");
    CHECK(it != NULL && strcmp(it->str, "a\"b\\c\n") == 0);
    it = toml_get(&d, "analog", "a");
    CHECK(it != NULL && strcmp(it->str, "lx-") == 0);
    it = toml_get(&d, "shape.lx", "gamma");
    CHECK(it != NULL && it->num == 1.3);
    it = toml_get(&d, "games", "steam:12 x");
    CHECK(it != NULL && strcmp(it->str, "drive") == 0);
    CHECK(toml_get(&d, "odd name.sub", "k") != NULL);
    CHECK(toml_has_table(&d, "shape.lx") && toml_has_table(&d, "analog") && !toml_has_table(&d, "shape"));
    CHECK(toml_get(&d, "analog", "name") == NULL);
    toml_free(&d);
}

static void test_empty_and_crlf(void)
{
    struct toml_doc d;
    CHECK(toml_parse("", &d) && d.count == 0);
    toml_free(&d);
    CHECK(toml_parse("\n\n# only a comment", &d) && d.count == 0);
    toml_free(&d);
    CHECK(toml_parse("a = 1\r\n[t]\r\nb = \"x\"\r\n", &d) && d.count == 2);
    CHECK(toml_get(&d, "t", "b") != NULL);
    toml_free(&d);
    CHECK(toml_parse("[empty]\n", &d) && d.count == 0 && toml_has_table(&d, "empty"));
    toml_free(&d);
}

static void refused(const char *text, const char *expect_line)
{
    struct toml_doc d;
    CHECK(!toml_parse(text, &d));
    CHECK(strncmp(d.error, expect_line, strlen(expect_line)) == 0);
    toml_free(&d);
}

/* A file is never half understood: what the parser does not know is an error with its line. */
static void test_refusals(void)
{
    refused("a = [1, 2]\n", "line 1:");
    refused("ok = 1\nb = { x = 1 }\n", "line 2:");
    refused("a.b = 1\n", "line 1:");
    refused("[[t]]\n", "line 1:");
    refused("a = \"\"\"multi\"\"\"\n", "line 1:");
    refused("a = \"unterminated\n", "line 1:");
    refused("a = \"bad \\q escape\"\n", "line 1:");
    refused("a = 1 2\n", "line 1:");
    refused("a = 0x10\n", "line 1:");
    refused("a = inf\n", "line 1:");
    refused("a = 2026-01-01\n", "line 1:");
    refused("a = truely\n", "line 1:");
    refused("a\n", "line 1:");
    refused("= 1\n", "line 1:");
    refused("[t\n", "line 1:");
    refused("[t] x\n", "line 1:");
    refused("\n\na = 1\na = 2\n", "line 4:");
    refused("a = \n", "line 1:");
}

static void test_load(void)
{
    struct toml_doc d;
    CHECK(!toml_load("/nonexistent/keystick/test.toml", &d));
    CHECK(d.error[0] != '\0');
    toml_free(&d);
}

int main(void)
{
    test_values();
    test_empty_and_crlf();
    test_refusals();
    test_load();
    return check_result("test_toml");
}
