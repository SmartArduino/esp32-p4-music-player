// Album art: JPEG to a square RGB565 thumbnail.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Crops the centre square of a w x h RGB565 image and resamples it to
// size x size by averaging the source pixels under each output pixel.
void cover_fit(const uint16_t *src, int w, int h, uint16_t *dst, int size);

// Decodes a baseline JPEG into a size x size thumbnail. Returns false for
// progressive, oversized or damaged images.
bool cover_decode(const uint8_t *jpeg, size_t length, uint16_t *dst, int size);
