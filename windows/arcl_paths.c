#ifndef _WIN32
#define _DEFAULT_SOURCE 1 /* realpath() under -std=c99 */
#endif
#include "arcl_paths.h"

#include "mcp_json.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define ARCL_PATH_MAX 1024
#else
#include <limits.h>
#include <unistd.h>
#define ARCL_PATH_MAX 4096
#endif

#if !defined(S_IFMT) && defined(_S_IFMT)
#define S_IFMT _S_IFMT
#endif
#if !defined(S_IFDIR) && defined(_S_IFDIR)
#define S_IFDIR _S_IFDIR
#endif

#define ARCL_MAX_ALLOW_ROOTS 16

static char g_state_dir[ARCL_PATH_MAX] = "arcl-state";
static char g_roots[ARCL_MAX_ALLOW_ROOTS][ARCL_PATH_MAX];
static int g_root_count;

static int is_sep(char c)
{
#ifdef _WIN32
    return c == '\\' || c == '/';
#else
    return c == '/';
#endif
}

static int is_absolute(const char *p)
{
#ifdef _WIN32
    return is_sep(p[0]) || (p[0] && p[1] == ':');
#else
    return p[0] == '/';
#endif
}

static int is_dir(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && (st.st_mode & S_IFMT) == S_IFDIR;
}

static int exists(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0;
}

/* Absolute, normalized form of `in`. Windows: lexical (_fullpath folds
 * "." and ".."). Elsewhere: realpath() of the path, or of its folder when
 * the file itself does not exist yet. */
static int make_absolute(const char *in, char *out, size_t out_size)
{
#ifdef _WIN32
    char buf[ARCL_PATH_MAX];
    size_t n;
    if (!_fullpath(buf, in, sizeof(buf)))
        return 0;
    n = strlen(buf);
    while (n > 3 && is_sep(buf[n - 1]))
        buf[--n] = '\0';
    if (n + 1 > out_size)
        return 0;
    memcpy(out, buf, n + 1);
    return 1;
#else
    char buf[PATH_MAX];
    if (realpath(in, buf))
    {
        if (strlen(buf) + 1 > out_size)
            return 0;
        strcpy(out, buf);
        return 1;
    }
    {
        /* Not there yet: resolve the folder, keep the last component. */
        char dir[PATH_MAX];
        const char *slash = strrchr(in, '/');
        const char *base;
        if (slash)
        {
            size_t dl = (size_t)(slash - in);
            if (dl == 0)
                dl = 1;
            if (dl >= sizeof(dir))
                return 0;
            memcpy(dir, in, dl);
            dir[dl] = '\0';
            base = slash + 1;
        }
        else
        {
            strcpy(dir, ".");
            base = in;
        }
        if (!*base || strcmp(base, ".") == 0 || strcmp(base, "..") == 0)
            return 0;
        if (!realpath(dir, buf))
            return 0;
        if (strlen(buf) + 1 + strlen(base) + 1 > out_size)
            return 0;
        snprintf(out, out_size, "%s%s%s", buf, strcmp(buf, "/") == 0 ? "" : "/", base);
        return 1;
    }
#endif
}

static int path_prefix_equal(const char *a, const char *b, size_t n)
{
#ifdef _WIN32
    return _strnicmp(a, b, n) == 0;
#else
    return strncmp(a, b, n) == 0;
#endif
}

static int within(const char *path, const char *root)
{
    size_t rl = strlen(root);
    if (rl == 0 || !path_prefix_equal(path, root, rl))
        return 0;
    if (is_sep(root[rl - 1]))
        return 1; /* root is a drive or "/" */
    return path[rl] == '\0' || is_sep(path[rl]);
}

void arcl_paths_set_state_dir(const char *dir)
{
    if (dir && *dir)
        snprintf(g_state_dir, sizeof(g_state_dir), "%s", dir);
}

const char *arcl_paths_state_dir(void)
{
    return g_state_dir;
}

int arcl_paths_add_allow_root(const char *dir)
{
    char abs_dir[ARCL_PATH_MAX];
    if (!dir || g_root_count >= ARCL_MAX_ALLOW_ROOTS)
        return 0;
    if (!make_absolute(dir, abs_dir, sizeof(abs_dir)) || !is_dir(abs_dir))
        return 0;
    snprintf(g_roots[g_root_count++], ARCL_PATH_MAX, "%s", abs_dir);
    return 1;
}

int arcl_paths_allow_root_count(void)
{
    return g_root_count;
}

const char *arcl_paths_allow_root(int index)
{
    return (index >= 0 && index < g_root_count) ? g_roots[index] : NULL;
}

int arcl_paths_valid_slot_name(const char *name)
{
    size_t i, n;
    if (!name)
        return 0;
    n = strlen(name);
    if (n < 1 || n > 64)
        return 0;
    for (i = 0; i < n; i++)
    {
        char c = name[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

static int make_dirs(const char *dir)
{
    char buf[ARCL_PATH_MAX];
    size_t i, n = strlen(dir);
    if (n == 0 || n >= sizeof(buf))
        return 0;
    memcpy(buf, dir, n + 1);
    for (i = 1; i <= n; i++)
    {
        if (buf[i] == '\0' || is_sep(buf[i]))
        {
            char saved = buf[i];
            buf[i] = '\0';
#ifdef _WIN32
            if (!(i == 2 && buf[1] == ':') && !is_dir(buf))
                _mkdir(buf);
#else
            if (!is_dir(buf))
                mkdir(buf, 0777);
#endif
            buf[i] = saved;
        }
    }
    return is_dir(dir);
}

int arcl_paths_slot_file(const char *slot, int create_dir, char *out, size_t out_size,
                         char *error_message, size_t error_size)
{
    if (!arcl_paths_valid_slot_name(slot))
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument",
            "slot must be a name of 1-64 characters from A-Z a-z 0-9 _ - (or an integer 0-9)");
        return 0;
    }
    if (create_dir && !make_dirs(g_state_dir))
    {
        char msg[ARCL_PATH_MAX + 64];
        snprintf(msg, sizeof(msg), "cannot create the state folder %s", g_state_dir);
        mcp_json_set_error_code(error_message, error_size, "internal", msg);
        return 0;
    }
#ifdef _WIN32
    snprintf(out, out_size, "%s\\%s.x68s", g_state_dir, slot);
#else
    snprintf(out, out_size, "%s/%s.x68s", g_state_dir, slot);
#endif
    return 1;
}

int arcl_paths_resolve(const char *requested, int for_write, int must_be_dir,
                       char *out, size_t out_size, char *error_message, size_t error_size)
{
    char joined[ARCL_PATH_MAX * 2];
    char abs_path[ARCL_PATH_MAX];
    int i;

    if (!requested || !*requested)
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "path must not be empty");
        return 0;
    }
    if (g_root_count == 0)
    {
        mcp_json_set_error_code(error_message, error_size, "path_denied",
            "host file access is off: start the server with --arcl-allow-root DIR");
        return 0;
    }
    if (is_absolute(requested))
        snprintf(joined, sizeof(joined), "%s", requested);
    else
#ifdef _WIN32
        snprintf(joined, sizeof(joined), "%s\\%s", g_roots[0], requested);
#else
        snprintf(joined, sizeof(joined), "%s/%s", g_roots[0], requested);
#endif
    if (!make_absolute(joined, abs_path, sizeof(abs_path)))
    {
        mcp_json_set_error_code(error_message, error_size, "not_found",
            for_write ? "the folder for this path does not exist" : "no such file or folder");
        return 0;
    }
    for (i = 0; i < g_root_count; i++)
        if (within(abs_path, g_roots[i]))
            break;
    if (i == g_root_count)
    {
        mcp_json_set_error_code(error_message, error_size, "path_denied",
            "path is outside every --arcl-allow-root folder");
        return 0;
    }
    if (must_be_dir && !is_dir(abs_path))
    {
        mcp_json_set_error_code(error_message, error_size, "not_found", "no such folder");
        return 0;
    }
    if (!for_write && !must_be_dir && !exists(abs_path))
    {
        mcp_json_set_error_code(error_message, error_size, "not_found", "no such file");
        return 0;
    }
    if (for_write)
    {
        /* The folder must exist and be inside the root too. */
        char dir[ARCL_PATH_MAX];
        size_t n = strlen(abs_path);
        while (n > 0 && !is_sep(abs_path[n - 1]))
            n--;
        if (n == 0 || n >= sizeof(dir))
        {
            mcp_json_set_error_code(error_message, error_size, "bad_argument", "path has no folder");
            return 0;
        }
        memcpy(dir, abs_path, n);
        dir[n] = '\0';
        if (!is_dir(dir))
        {
            mcp_json_set_error_code(error_message, error_size, "not_found", "the folder for this path does not exist");
            return 0;
        }
        if (is_dir(abs_path))
        {
            mcp_json_set_error_code(error_message, error_size, "bad_argument", "path names a folder, not a file");
            return 0;
        }
    }
    if (strlen(abs_path) + 1 > out_size)
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "path too long");
        return 0;
    }
    strcpy(out, abs_path);
    return 1;
}
