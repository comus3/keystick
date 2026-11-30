/* config: where things live, and which game switches which preset on.
 *
 *     [games]                     # game key (as announced on the event socket) -> preset
 *     "steam:12345" = "drive"
 */
#ifndef KS_CONFIG_H
#define KS_CONFIG_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

struct ks_game {
    char key[128];
    char preset[64];
};

struct ks_config {
    struct ks_game *games;
    size_t game_count;
    char presets_dir[PATH_MAX];
    char state_dir[PATH_MAX];
};

/* Configuration directory: $KEYSTICK_CONFIG_DIR, else $XDG_CONFIG_HOME/keystick, else
 * ~/.config/keystick. State directory: $KEYSTICK_STATE_DIR, else $XDG_STATE_HOME/keystick, else
 * ~/.local/state/keystick. */
void ks_config_dirs(char config_dir[PATH_MAX], char state_dir[PATH_MAX]);

/* path NULL = config.toml of the configuration directory. A missing file is an empty
 * configuration; false (with a reason, and still usable defaults) for one that cannot be read. */
bool ks_config_load(const char *path, struct ks_config *cfg, char *err, size_t errlen);
void ks_config_free(struct ks_config *cfg);
const char *ks_config_preset_for(const struct ks_config *cfg, const char *game_key);

#endif
