#include "cover.h"

void cover_fit(const uint16_t *src, int w, int h, uint16_t *dst, int size)
{
    int side = w < h ? w : h, left = (w - side) / 2, top = (h - side) / 2;
    for (int y = 0; y < size; y++) {
        int y0 = top + y * side / size, y1 = top + (y + 1) * side / size;
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < size; x++) {
            int x0 = left + x * side / size, x1 = left + (x + 1) * side / size;
            if (x1 <= x0) x1 = x0 + 1;
            uint32_t r = 0, g = 0, b = 0, n = (uint32_t)((x1 - x0) * (y1 - y0));
            for (int sy = y0; sy < y1; sy++) {
                for (int sx = x0; sx < x1; sx++) {
                    uint16_t p = src[sy * w + sx];
                    r += p >> 11;
                    g += (p >> 5) & 0x3F;
                    b += p & 0x1F;
                }
            }
            dst[y * size + x] = (uint16_t)((r + n / 2) / n << 11 | (g + n / 2) / n << 5 | (b + n / 2) / n);
        }
    }
}

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "jpeg_decoder.h"

bool cover_decode(const uint8_t *jpeg, size_t length, uint16_t *dst, int size)
{
    static const char *TAG = "cover";
    esp_jpeg_image_cfg_t cfg = {
        .indata = (uint8_t *)jpeg,
        .indata_size = (uint32_t)length,
        .out_format = JPEG_IMAGE_FORMAT_RGB565,
    };
    esp_jpeg_image_output_t out;
    if (esp_jpeg_get_image_info(&cfg, &out) != ESP_OK || !out.width || !out.height) {
        ESP_LOGW(TAG, "Not a baseline JPEG");
        return false;
    }
    // Pick the coarsest decoder scale that still covers the thumbnail.
    int side = out.width < out.height ? out.width : out.height, scale = 0;
    while (scale < 3 && (side >> (scale + 1)) >= size) scale++;
    cfg.out_scale = (esp_jpeg_image_scale_t)scale;
    if (esp_jpeg_get_image_info(&cfg, &out) != ESP_OK || (uint32_t)out.width * out.height > 1600u * 1600u) {
        ESP_LOGW(TAG, "Cover too large");
        return false;
    }
    cfg.outbuf_size = (uint32_t)out.width * out.height * 2;
    cfg.outbuf = heap_caps_malloc(cfg.outbuf_size, MALLOC_CAP_SPIRAM);
    bool ok = cfg.outbuf && esp_jpeg_decode(&cfg, &out) == ESP_OK;
    if (ok) cover_fit((const uint16_t *)cfg.outbuf, out.width, out.height, dst, size);
    else ESP_LOGW(TAG, "Cover decode failed");
    heap_caps_free(cfg.outbuf);
    return ok;
}
#endif
