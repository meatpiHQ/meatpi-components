/*
 * This file is part of the MeatPi components project.
 *
 * Copyright (C) 2022-2026 MeatPi Electronics.
 * Written by Ali Slim <ali@meatpi.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file filesystem_tree.c
 * @brief Remove a directory with everything in it (2026-12-04, the factory
 *        reset that also erases the SD card's logs and backup copies).
 *
 * Plain POSIX and nothing of the IDF but esp_err.h, so the host test runs
 * it on a real directory. One path buffer for the whole walk, one open
 * directory per level, FS_TREE_DEPTH_MAX levels at most.
 *
 * A directory is read to its end while its entries are removed, then
 * removed itself. A filesystem that skips an entry because the directory
 * changed under the read leaves it for the next pass: a directory that is
 * not empty is read again as long as the pass before removed something.
 */
#include "filesystem.h"

#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "filesystem_private.h"

static bool is_dir(const char *path, const struct dirent *e)
{
#ifdef DT_DIR
    if (e->d_type == DT_DIR)
    {
        return true;
    }

    if (e->d_type == DT_REG)
    {
        return false;
    }
#else
    (void)e;
#endif

    struct stat st;

    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* path[0..len) names a directory: true when it is gone afterwards */
static bool tree_rm(char *path, size_t len, int depth, fs_tree_count_t *c)
{
    for (;;)
    {
        DIR *d = opendir(path);

        if (d == NULL)
        {
            return errno == ENOENT;
        }

        uint32_t       removed = 0;
        struct dirent *e;

        while ((e = readdir(d)) != NULL)
        {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            {
                continue;
            }

            size_t n = strlen(e->d_name);

            if (len + 1 + n + 1 > FS_TREE_PATH_MAX)
            {
                continue; /* does not fit: it stays, and so does this directory */
            }

            path[len] = '/';
            memcpy(path + len + 1, e->d_name, n + 1);

            if (is_dir(path, e))
            {
                if (depth + 1 < FS_TREE_DEPTH_MAX &&
                    tree_rm(path, len + 1 + n, depth + 1, c))
                {
                    removed++;
                }
            }
            else if (unlink(path) == 0)
            {
                c->files++;
                removed++;
            }

            path[len] = '\0';
        }

        closedir(d);

        if (rmdir(path) == 0)
        {
            c->dirs++;
            return true;
        }

        if (errno == ENOENT)
        {
            return true;
        }

        if (removed == 0)
        {
            return false; /* what is left cannot be removed */
        }
    }
}

esp_err_t fs_tree_remove(const char *root, fs_tree_count_t *out)
{
    fs_tree_count_t c = { 0 };
    struct stat     st;

    if (out != NULL)
    {
        *out = c;
    }

    if (root == NULL || root[0] == '\0')
    {
        return ESP_ERR_INVALID_ARG;
    }

    size_t len = strlen(root);

    if (len + 1 > FS_TREE_PATH_MAX)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (stat(root, &st) != 0)
    {
        return (errno == ENOENT) ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    }

    if (!S_ISDIR(st.st_mode))
    {
        return ESP_ERR_INVALID_ARG; /* a file has filesystem_delete() */
    }

    char *path = malloc(FS_TREE_PATH_MAX);

    if (path == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    memcpy(path, root, len + 1);

    bool gone = tree_rm(path, len, 0, &c);

    free(path);

    if (out != NULL)
    {
        *out = c;
    }

    return gone ? ESP_OK : ESP_FAIL;
}
