/*
 * atperson bootstrap: first-run environment preparation.
 *
 * When the data directory ($XDG_STATE_HOME/ewanc26/atperson, by default
 * ~/.local/state/ewanc26/atperson) or the .env file does not
 * exist, this module creates both before any other command runs:
 *
 *   - the data directory (mode 0700, owner-only);
 *   - a .env template listing every environment variable atperson reads,
 *     with empty values and inline documentation, mode 0600.
 *
 * Everything is plain C23 in the core layer: no learning logic, no C++, no
 * network. The runtime (C++) calls atp_bootstrap_home() early in main() and
 * prints the returned notice so the first run is self-explanatory. The
 * bootstrap is idempotent: an existing directory or .env is never touched.
 */

#include "atperson/bootstrap.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define ATP_BOOTSTRAP_NOTICE_BYTES 512

static const char *const atp_env_template =
    "# atperson environment\n"
    "#\n"
    "# This file was created automatically on first run. atperson reads these\n"
    "# values from the environment; it does not parse this file itself.\n"
    "# Fill it in and source it (or export the variables) before running\n"
    "# `atperson sync` or `atperson cursor`:\n"
    "#\n"
    "#   set -a; . \"$HOME/.local/state/ewanc26/atperson/.env\"; set +a\n"
    "#\n"
    "# Do not commit this file. Mode 0600.\n"
    "\n"
    "# Account credentials for authenticated timeline sync.\n"
    "ATPERSON_IDENTIFIER=\n"
    "ATPERSON_APP_PASSWORD=\n"
    "# Master permission for network writes. Keep false/unset until the\n"
    "# initial neural training run has completed and you explicitly opt in.\n"
    "ATPERSON_ALLOW_EXTERNAL_PUBLISHING=false\n"
    "# Non-secret entity DID. Required for unauthenticated Jetstream learning\n"
    "# so self-authored public records can be excluded by policy.\n"
    "ATPERSON_SELF_DID=\n"
    "\n"
    "# PDS/service URL (optional, default https://bsky.social).\n"
    "ATPERSON_SERVICE=\n"
    "\n"
    "# Data directory override (optional, default ~/.local/state/ewanc26/atperson).\n"
    "ATPERSON_HOME=\n"
    "\n"
    "# Per-path overrides (optional; defaults live under the data directory).\n"
    "ATPERSON_STATE=\n"
    "ATPERSON_LEDGER=\n"
    "ATPERSON_INGESTION_STATE=\n"
    "ATPERSON_JETSTREAM_STATE=\n"
    "ATPERSON_CONTROL_STATE=\n"
    "ATPERSON_OUTBOUND_POLICY=\n"
    "ATPERSON_OUTBOUND_BUDGET=\n"
    "ATPERSON_OUTBOUND_AUDIT=\n"
    "ATPERSON_ACTION_JOURNAL=\n"
    "\n"
    "# Runtime resource overrides. Empty or 0 keeps automatic host/container\n"
    "# budgeting; see `atperson resources` and docs/resources.md.\n"
    "ATPERSON_MEMORY_BUDGET_BYTES=\n"
    "ATPERSON_DISK_RESERVE_BYTES=\n"
    "ATPERSON_NODE_CAPACITY=\n"
    "ATPERSON_EDGE_CAPACITY=\n"
    "# First-creation neural topology overrides. Existing persisted models keep\n"
    "# their active topology; class and explicit shape forms are exclusive.\n"
    "ATPERSON_NEURAL_CAPACITY=\n"
    "ATPERSON_NEURAL_EMBEDDING_DIM=\n"
    "ATPERSON_NEURAL_HIDDEN_LAYERS=\n"
    "ATPERSON_NEURAL_HIDDEN_WIDTHS=\n"
    "ATPERSON_SYNC_PAGE_SIZE=\n"
    "ATPERSON_SYNC_MAX_OBSERVATIONS=\n"
    "\n"
    "# Public Jetstream ingestion (optional). The live stream is unauthenticated.\n"
    "ATPERSON_JETSTREAM_ENDPOINT=\n"
    "ATPERSON_JETSTREAM_COLLECTIONS_FILE=\n"
    "ATPERSON_JETSTREAM_DIDS_FILE=\n"
    "\n"
    "# Daemon tuning (optional).\n"
    "ATPERSON_DAEMON_PAGES_PER_CYCLE=\n"
    "ATPERSON_DAEMON_POLL_MS=\n"
    "ATPERSON_DAEMON_CATCHUP_MS=\n"
    "ATPERSON_DAEMON_MAX_CYCLES=\n"
    "ATPERSON_DAEMON_SNAPSHOT_EVERY=\n"
    "ATPERSON_DAEMON_BACKOFF_INITIAL_MS=\n"
    "ATPERSON_DAEMON_BACKOFF_MAX_MS=\n"
    "ATPERSON_DAEMON_BACKOFF_FACTOR=\n"
    "ATPERSON_DAEMON_BACKOFF_JITTER=\n"
    "\n"
    "# Advisory audit (optional): sends a bounded decision trace to\n"
    "# api.typesafe.ai for a non-authoritative judgement when `atperson audit`\n"
    "# is run. Learning, planning and network policy are never affected.\n"
    "ATPERSON_TYPESAFE_API_KEY=\n";

static int atp_mkdir_p(const char *path) {
    /* mkdir -p in C. Walk the path creating each missing component. */
    char buffer[4096];
    const size_t length = strlen(path);
    if (length == 0 || length >= sizeof(buffer)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(buffer, path, length + 1);

    for (char *cursor = buffer + 1; *cursor != '\0'; ++cursor) {
        if (*cursor != '/') {
            continue;
        }
        *cursor = '\0';
        if (mkdir(buffer, 0700) != 0 && errno != EEXIST) {
            return -1;
        }
        *cursor = '/';
    }
    return mkdir(buffer, 0700);
}

static int atp_write_env_file(const char *path) {
    const int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        return -1;
    }
    const size_t length = strlen(atp_env_template);
    const ssize_t written = write(fd, atp_env_template, length);
    const int saved_errno = errno;
    if (close(fd) != 0 && written >= 0) {
        return -1;
    }
    if (written < 0) {
        errno = saved_errno;
        return -1;
    }
    if ((size_t)written != length) {
        errno = EIO;
        return -1;
    }
    return 0;
}

atp_status atp_bootstrap_home(const char *home_directory, char *notice,
                              size_t notice_bytes) {
    if (home_directory == NULL || home_directory[0] == '\0') {
        return ATP_ERR_INVALID_ARGUMENT;
    }
    if (notice != NULL && notice_bytes > 0) {
        notice[0] = '\0';
    }

    struct stat info;
    const bool have_dir = stat(home_directory, &info) == 0;
    if (have_dir && !S_ISDIR(info.st_mode)) {
        return ATP_ERR_IO;
    }

    /* Create the data directory when missing. */
    bool created_dir = false;
    if (!have_dir) {
        if (atp_mkdir_p(home_directory) != 0) {
            return ATP_ERR_IO;
        }
        created_dir = true;
    }

    /* Create the .env template when missing. */
    char env_path[4096];
    int written = snprintf(env_path, sizeof(env_path), "%s/.env", home_directory);
    if (written < 0 || (size_t)written >= sizeof(env_path)) {
        return ATP_ERR_IO;
    }

    bool created_env = false;
    if (stat(env_path, &info) != 0) {
        if (errno != ENOENT || atp_write_env_file(env_path) != 0) {
            return ATP_ERR_IO;
        }
        created_env = true;
    }

    if (notice != NULL && (created_dir || created_env)) {
        if (created_dir && created_env) {
            snprintf(notice, notice_bytes,
                     "created data directory %s and .env template; fill in "
                     "ATPERSON_IDENTIFIER and ATPERSON_APP_PASSWORD before running sync",
                     home_directory);
        } else if (created_dir) {
            snprintf(notice, notice_bytes, "created data directory %s", home_directory);
        } else {
            snprintf(notice, notice_bytes,
                     "created .env template at %s; fill in ATPERSON_IDENTIFIER and "
                     "ATPERSON_APP_PASSWORD before running sync",
                     env_path);
        }
    }
    return ATP_OK;
}

const char *atp_default_home_directory(char *out_buffer, size_t buffer_bytes,
                                        size_t *required_bytes) {
    if (out_buffer == NULL || buffer_bytes == 0) {
        if (required_bytes != NULL) {
            *required_bytes = 0;
        }
        return NULL;
    }

    const char *override = getenv("ATPERSON_HOME");
    if (override != NULL && override[0] != '\0') {
        const size_t length = strlen(override);
        if (required_bytes != NULL) {
            *required_bytes = length + 1;
        }
        if (length + 1 > buffer_bytes) {
            return NULL;
        }
        memcpy(out_buffer, override, length + 1);
        return out_buffer;
    }

    const char *home = getenv("HOME");
    if (home == NULL || home[0] == '\0') {
        if (required_bytes != NULL) {
            *required_bytes = sizeof(".atperson");
        }
        if (buffer_bytes < sizeof(".atperson")) {
            return NULL;
        }
        memcpy(out_buffer, ".atperson", sizeof(".atperson"));
        return out_buffer;
    }

    const char *xdg_state = getenv("XDG_STATE_HOME");
    const int written =
        (xdg_state != NULL && xdg_state[0] == '/')
            ? snprintf(out_buffer, buffer_bytes, "%s/ewanc26/atperson", xdg_state)
            : snprintf(out_buffer, buffer_bytes, "%s/.local/state/ewanc26/atperson", home);
    if (required_bytes != NULL) {
        *required_bytes = (written < 0) ? 0 : (size_t)written + 1;
    }
    if (written < 0 || (size_t)written >= buffer_bytes) {
        return NULL;
    }
    return out_buffer;
}

atp_status atp_adopt_legacy_home(void) {
    /* An explicit ATPERSON_HOME is the user's own choice: leave it alone. */
    const char *explicit_home = getenv("ATPERSON_HOME");
    if (explicit_home != NULL && explicit_home[0] != '\0') {
        return ATP_OK;
    }
    const char *home = getenv("HOME");
    if (home == NULL || home[0] == '\0') {
        return ATP_OK;
    }

    char target[4096];
    if (atp_default_home_directory(target, sizeof(target), NULL) == NULL) {
        return ATP_ERR_IO;
    }
    char legacy[4096];
    if (snprintf(legacy, sizeof(legacy), "%s/.ewanc26/atperson", home) < 0) {
        return ATP_ERR_IO;
    }

    struct stat st;
    if (stat(target, &st) == 0 || stat(legacy, &st) != 0 || !S_ISDIR(st.st_mode)) {
        return ATP_OK;
    }

    /* Create the parent of the target, then move the folder into place once. */
    char parent[4096];
    memcpy(parent, target, strlen(target) + 1);
    char *slash = strrchr(parent, '/');
    if (slash != NULL && slash != parent) {
        *slash = '\0';
        if (atp_mkdir_p(parent) != 0 && errno != EEXIST) {
            return ATP_ERR_IO;
        }
    }
    if (rename(legacy, target) != 0) {
        return ATP_ERR_IO;
    }

    char legacy_root[4096];
    if (snprintf(legacy_root, sizeof(legacy_root), "%s/.ewanc26", home) >= 0) {
        rmdir(legacy_root); /* only succeeds when nothing else is left in it */
    }
    return ATP_OK;
}
