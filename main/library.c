#include "library.h"
#include "decoder.h"
#include "text.h"

#include <ctype.h>
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

// Orders "2.mp3" before "10.mp3" and ignores ASCII case.
static int natural(const void *x, const void *y)
{
    const unsigned char *a = (const unsigned char *)((const track_t *)x)->path;
    const unsigned char *b = (const unsigned char *)((const track_t *)y)->path;
    while (*a && *b) {
        if (isdigit(*a) && isdigit(*b)) {
            while (*a == '0') a++;
            while (*b == '0') b++;
            size_t la = 0, lb = 0;
            while (isdigit(a[la])) la++;
            while (isdigit(b[lb])) lb++;
            if (la != lb) return la < lb ? -1 : 1;
            int c = memcmp(a, b, la);
            if (c) return c;
            a += la;
            b += lb;
        } else {
            int ca = tolower(*a), cb = tolower(*b);
            if (ca != cb) return ca < cb ? -1 : 1;
            a++;
            b++;
        }
    }
    return (*a != 0) - (*b != 0);
}

static bool walk(library_t *lib, const char *dir, int depth)
{
    DIR *d = opendir(dir);
    if (!d) return false;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        char path[LIBRARY_PATH];
        struct stat st;
        if (e->d_name[0] == '.') continue;      // hidden files and macOS "._" companions
        if (snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >= (int)sizeof(path)) continue;
        if (stat(path, &st)) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < 3) walk(lib, path, depth + 1);
        } else if (decoder_supports(e->d_name)) {
            if (lib->count == LIBRARY_MAX_TRACKS) {
                lib->truncated = true;
                break;
            }
            track_t *t = &lib->tracks[lib->count++];
            strcpy(t->path, path);
            size_t stem = (size_t)(strrchr(e->d_name, '.') - e->d_name);
            text_from_legacy((const uint8_t *)e->d_name, stem, t->name, sizeof(t->name));
        }
    }
    closedir(d);
    return true;
}

bool library_scan(library_t *lib, const char *root)
{
    library_free(lib);
    lib->tracks = malloc(sizeof(track_t) * LIBRARY_MAX_TRACKS);
    if (!lib->tracks || !walk(lib, root, 0)) {
        library_free(lib);
        return false;
    }
    qsort(lib->tracks, (size_t)lib->count, sizeof(track_t), natural);
    track_t *fit = realloc(lib->tracks, sizeof(track_t) * (size_t)(lib->count ? lib->count : 1));
    if (fit) lib->tracks = fit;
    return true;
}

void library_free(library_t *lib)
{
    free(lib->tracks);
    memset(lib, 0, sizeof(*lib));
}

bool library_sibling(const char *path, const char *ext, char *out, size_t cap)
{
    const char *dot = strrchr(path, '.'), *slash = strrchr(path, '/');
    size_t stem = dot && (!slash || dot > slash) ? (size_t)(dot - path) : strlen(path);
    return snprintf(out, cap, "%.*s%s", (int)stem, path, ext) < (int)cap;
}

bool library_in_folder(const char *path, const char *name, char *out, size_t cap)
{
    const char *slash = strrchr(path, '/');
    size_t dir = slash ? (size_t)(slash - path) : 0;
    return snprintf(out, cap, "%.*s/%s", (int)dir, path, name) < (int)cap;
}
