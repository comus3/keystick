#include "config.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "toml.h"

static void pick_dir(char out[PATH_MAX], const char *own_var, const char *xdg_var, const char *home_rel)
{
    const char *own = getenv(own_var);
    const char *xdg = getenv(xdg_var);
    const char *home = getenv("HOME");
    int w;
    if (own != NULL && own[0] != '\0') {
        w = snprintf(out, PATH_MAX, "%s", own);
    } else if (xdg != NULL && xdg[0] == '/') {
        w = snprintf(out, PATH_MAX, "%s/keystick", xdg);
    } else {
        w = snprintf(out, PATH_MAX, "%s/%s/keystick", home != NULL ? home : "", home_rel);
    }
    if (w < 0 || w >= PATH_MAX) {
        out[0] = '\0';
    }
}

void ks_config_dirs(char config_dir[PATH_MAX], char state_dir[PATH_MAX])
{
    pick_dir(config_dir, "KEYSTICK_CONFIG_DIR", "XDG_CONFIG_HOME", ".config");
    pick_dir(state_dir, "KEYSTICK_STATE_DIR", "XDG_STATE_HOME", ".local/state");
}

bool ks_config_load(const char *path, struct ks_config *cfg, char *err, size_t errlen)
{
    char config_dir[PATH_MAX];
    char file[PATH_MAX];
    memset(cfg, 0, sizeof *cfg);
    ks_config_dirs(config_dir, cfg->state_dir);
    if (path == NULL) {
        int w = snprintf(file, sizeof file, "%s/config.toml", config_dir);
        if (w < 0 || (size_t)w >= sizeof file) {
            (void)snprintf(err, errlen, "configuration path too long");
            return false;
        }
        path = file;
    }
    /* the presets sit next to the configuration file */
    const char *slash = strrchr(path, '/');
    int dir_len = slash != NULL ? (int)(slash - path) : 1;
    int w = snprintf(cfg->presets_dir, sizeof cfg->presets_dir, "%.*s/presets", dir_len, slash != NULL ? path : ".");
    if (w < 0 || (size_t)w >= sizeof cfg->presets_dir) {
        cfg->presets_dir[0] = '\0';
    }
    if (access(path, F_OK) != 0 && errno == ENOENT) {
        return true;
    }
    struct toml_doc doc;
    bool ok = toml_load(path, &doc);
    if (!ok) {
        (void)snprintf(err, errlen, "%.200s: %s", path, doc.error);
    } else if (doc.count > 0) {
        cfg->games = calloc(doc.count, sizeof *cfg->games);
        for (size_t i = 0; cfg->games != NULL && i < doc.count; i++) {
            const struct toml_item *it = &doc.items[i];
            if (strcmp(it->table, "games") == 0 && it->type == TOML_STRING) {
                struct ks_game *g = &cfg->games[cfg->game_count++];
                (void)snprintf(g->key, sizeof g->key, "%s", it->key);
                (void)snprintf(g->preset, sizeof g->preset, "%s", it->str);
            }
        }
    }
    toml_free(&doc);
    return ok;
}

void ks_config_free(struct ks_config *cfg)
{
    free(cfg->games);
    cfg->games = NULL;
    cfg->game_count = 0;
}

const char *ks_config_preset_for(const struct ks_config *cfg, const char *game_key)
{
    for (size_t i = 0; i < cfg->game_count; i++) {
        if (strcmp(cfg->games[i].key, game_key) == 0) {
            return cfg->games[i].preset;
        }
    }
    return NULL;
}
