// The list of playable files on the card.
#pragma once
#include <stdbool.h>
#include <stddef.h>

enum { LIBRARY_MAX_TRACKS = 2000, LIBRARY_PATH = 256, LIBRARY_NAME = 96 };

typedef struct {
    char path[LIBRARY_PATH];
    char name[LIBRARY_NAME];        // file name without the extension, UTF-8
} track_t;

typedef struct {
    track_t *tracks;
    int count;
    bool truncated;                 // more files exist than LIBRARY_MAX_TRACKS
} library_t;

// Collects supported files under root, three folder levels deep, in natural
// name order. Returns false when root cannot be opened or memory runs out.
bool library_scan(library_t *lib, const char *root);
void library_free(library_t *lib);

// Replaces the extension of path, for "song.lrc" next to "song.mp3".
bool library_sibling(const char *path, const char *ext, char *out, size_t cap);
// Builds "<folder of path>/<name>".
bool library_in_folder(const char *path, const char *name, char *out, size_t cap);
