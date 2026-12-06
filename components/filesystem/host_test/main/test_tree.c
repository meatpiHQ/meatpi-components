/* Host tests for the tree removal (filesystem_tree.c, 2026-12-04): a real
   directory under the host's temporary folder, made and looked at with
   plain POSIX. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "unity.h"

#include "filesystem_private.h"

static char s_base[96];

static void base_make(void)
{
    snprintf(s_base, sizeof(s_base), "/tmp/fs_tree_test_XXXXXX");
    TEST_ASSERT_NOT_NULL(mkdtemp(s_base));
}

static void dir_make(const char *rel)
{
    char p[512];

    snprintf(p, sizeof(p), "%s/%s", s_base, rel);
    TEST_ASSERT_EQUAL(0, mkdir(p, 0775));
}

static void file_make(const char *rel)
{
    char  p[512];
    FILE *f;

    snprintf(p, sizeof(p), "%s/%s", s_base, rel);
    f = fopen(p, "wb");
    TEST_ASSERT_NOT_NULL(f);
    fputs("x", f);
    fclose(f);
}

static bool there(const char *rel)
{
    char        p[512];
    struct stat st;

    snprintf(p, sizeof(p), "%s/%s", s_base, rel);
    return stat(p, &st) == 0;
}

static const char *at(const char *rel)
{
    static char p[512];

    snprintf(p, sizeof(p), "%s/%s", s_base, rel);
    return p;
}

void test_tree_remove_takes_files_and_folders(void)
{
    fs_tree_count_t c;
    char            name[64];

    base_make();
    dir_make("logs");
    file_make("logs/2026-12-01.db");
    file_make("logs/2026-12-01.db-journal");
    dir_make("logs/can");
    file_make("logs/can/a.asc");
    dir_make("logs/can/empty");
    dir_make("backups");
    dir_make("backups/wican-0123456789ab");
    dir_make("backups/wican-0123456789ab/latest");
    file_make("backups/wican-0123456789ab/latest/manifest.json");
    file_make("mine.txt");

    /* a folder with more files than one read of a directory hands out */
    dir_make("many");

    for (int i = 0; i < 300; i++)
    {
        snprintf(name, sizeof(name), "many/devlog_%010d.log", i);
        file_make(name);
    }

    TEST_ASSERT_EQUAL(ESP_OK, fs_tree_remove(at("logs"), &c));
    TEST_ASSERT_EQUAL_UINT32(3, c.files);
    TEST_ASSERT_EQUAL_UINT32(3, c.dirs); /* logs, can, empty */
    TEST_ASSERT_FALSE(there("logs"));

    TEST_ASSERT_EQUAL(ESP_OK, fs_tree_remove(at("backups"), &c));
    TEST_ASSERT_EQUAL_UINT32(1, c.files);
    TEST_ASSERT_EQUAL_UINT32(3, c.dirs);
    TEST_ASSERT_FALSE(there("backups"));

    TEST_ASSERT_EQUAL(ESP_OK, fs_tree_remove(at("many"), &c));
    TEST_ASSERT_EQUAL_UINT32(300, c.files);
    TEST_ASSERT_EQUAL_UINT32(1, c.dirs);
    TEST_ASSERT_FALSE(there("many"));

    /* what was not named is still there */
    TEST_ASSERT_TRUE(there("mine.txt"));

    /* the counts are optional */
    dir_make("again");
    file_make("again/x");
    TEST_ASSERT_EQUAL(ESP_OK, fs_tree_remove(at("again"), NULL));
    TEST_ASSERT_FALSE(there("again"));

    TEST_ASSERT_EQUAL(0, unlink(at("mine.txt")));
    TEST_ASSERT_EQUAL(0, rmdir(s_base));
}

void test_tree_remove_of_nothing_a_file_and_a_bad_path(void)
{
    fs_tree_count_t c = { .files = 7, .dirs = 7 };
    char            longp[FS_TREE_PATH_MAX + 8];

    base_make();
    file_make("file.txt");

    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, fs_tree_remove(at("nothing"), &c));
    TEST_ASSERT_EQUAL_UINT32(0, c.files);
    TEST_ASSERT_EQUAL_UINT32(0, c.dirs);

    /* a file is not a tree: it stays */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, fs_tree_remove(at("file.txt"), &c));
    TEST_ASSERT_TRUE(there("file.txt"));

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, fs_tree_remove(NULL, &c));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, fs_tree_remove("", &c));

    memset(longp, 'a', sizeof(longp) - 1);
    longp[0] = '/';
    longp[sizeof(longp) - 1] = '\0';
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, fs_tree_remove(longp, &c));

    TEST_ASSERT_EQUAL(0, unlink(at("file.txt")));
    TEST_ASSERT_EQUAL(0, rmdir(s_base));
}

void test_tree_remove_leaves_what_lies_too_deep(void)
{
    fs_tree_count_t c;
    char            rel[256] = "deep";
    char            cmd[256];

    base_make();
    dir_make("deep");
    file_make("deep/top.txt");

    /* FS_TREE_DEPTH_MAX folders below the root, a file in the last one:
       one level more than the walk follows */
    for (int i = 0; i < FS_TREE_DEPTH_MAX; i++)
    {
        strcat(rel, "/d");
        dir_make(rel);
    }

    strcat(rel, "/bottom.txt");
    file_make(rel);

    TEST_ASSERT_EQUAL(ESP_FAIL, fs_tree_remove(at("deep"), &c));
    TEST_ASSERT_EQUAL_UINT32(1, c.files);   /* top.txt went */
    TEST_ASSERT_EQUAL_UINT32(0, c.dirs);    /* no folder above the rest did */
    TEST_ASSERT_FALSE(there("deep/top.txt"));
    TEST_ASSERT_TRUE(there(rel));

    /* one level less is removed whole */
    dir_make("ok");
    strcpy(rel, "ok");

    for (int i = 0; i < FS_TREE_DEPTH_MAX - 1; i++)
    {
        strcat(rel, "/d");
        dir_make(rel);
    }

    strcat(rel, "/bottom.txt");
    file_make(rel);
    TEST_ASSERT_EQUAL(ESP_OK, fs_tree_remove(at("ok"), &c));
    TEST_ASSERT_EQUAL_UINT32(1, c.files);
    TEST_ASSERT_EQUAL_UINT32(FS_TREE_DEPTH_MAX, c.dirs);
    TEST_ASSERT_FALSE(there("ok"));

    /* tidy up what the first half left, with the host's own tool */
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", s_base);
    TEST_ASSERT_EQUAL(0, system(cmd));
}
