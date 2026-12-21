// Minimal C wrapper around Apple's ALACDecoder, matching squeezelite's alac_wrapper.h
// (plus an explicit input length so malformed network packets can't corrupt memory).
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "ALACDecoder.h"
#include "ALACBitUtilities.h"
#include "alac_wrapper.h"

struct alac_codec_s {
    ALACDecoder *decoder;
    unsigned block_size;
    unsigned char channels;
    unsigned char sample_size;
    uint8_t *scratch;       // zero-padded copy of the packet (Apple's bit reader over-reads)
    size_t scratch_size;
};

// Apple's BitBuffer/dyn_decomp only check the end of the buffer between elements and
// dyn_decomp's limit is relative to the current position, so a corrupt packet can make
// it read up to ~len bytes plus one uncompressed frame (2 ch x 32 bit) past the end.
// Decoding from a zero-padded scratch copy keeps all those reads inside our own memory.
#define ALAC_SCRATCH_SIZE(block) (2 * ALAC_MAX_INPUT + 8 * (size_t)(block) + 256)

extern "C" struct alac_codec_s *alac_create_decoder(int magic_cookie_size, unsigned char *magic_cookie,
                                                    unsigned char *sample_size, unsigned *sample_rate,
                                                    unsigned char *channels, unsigned int *block_size)
{
    struct alac_codec_s *codec = (struct alac_codec_s *)calloc(1, sizeof(*codec));
    if (!codec) return NULL;
    codec->decoder = new ALACDecoder();
    if (codec->decoder->Init(magic_cookie, magic_cookie_size) != 0) {
        delete codec->decoder;
        free(codec);
        return NULL;
    }
    const ALACSpecificConfig &cfg = codec->decoder->mConfig;
    // the RTP layer hands us frame_size * 4 bytes per packet: 16-bit, <= 2 channels only
    if (cfg.bitDepth != 16 || cfg.numChannels < 1 || cfg.numChannels > 2 ||
        cfg.frameLength == 0 || cfg.frameLength > ALAC_MAX_FRAMES) {
        printf("alac: unsupported config (bits=%u ch=%u frame=%lu)\n", cfg.bitDepth, cfg.numChannels,
               (unsigned long)cfg.frameLength);
        delete codec->decoder;
        free(codec);
        return NULL;
    }
    codec->block_size = cfg.frameLength;
    codec->channels = cfg.numChannels;
    codec->sample_size = cfg.bitDepth;
    codec->scratch_size = ALAC_SCRATCH_SIZE(cfg.frameLength);
    codec->scratch = (uint8_t *)calloc(1, codec->scratch_size);
    if (!codec->scratch) {
        delete codec->decoder;
        free(codec);
        return NULL;
    }
    if (sample_size) *sample_size = cfg.bitDepth;
    if (sample_rate) *sample_rate = cfg.sampleRate;
    if (channels) *channels = cfg.numChannels;
    if (block_size) *block_size = cfg.frameLength;
    return codec;
}

extern "C" void alac_delete_decoder(struct alac_codec_s *codec)
{
    if (!codec) return;
    delete codec->decoder;
    free(codec->scratch);
    free(codec);
}

// Decodes one ALAC packet of `len` bytes into interleaved 16-bit PCM. `output` must hold
// block_size * channels * 2 bytes; RAOP is always 16-bit stereo (channels = 2).
extern "C" bool alac_to_pcm(struct alac_codec_s *codec, unsigned char *input, int len,
                            unsigned char *output, char channels, unsigned *out_frames)
{
    uint32_t frames = 0;
    if (out_frames) *out_frames = 0;
    if (!codec || !input || !output || len <= 0 || len > ALAC_MAX_INPUT || channels < 1 || channels > 2)
        return false;

    memcpy(codec->scratch, input, len);
    memset(codec->scratch + len, 0, codec->scratch_size - len);

    BitBuffer bits;
    BitBufferInit(&bits, codec->scratch, len);
    int32_t err = codec->decoder->Decode(&bits, output, codec->block_size, channels, &frames);
    if (err || frames == 0 || frames > codec->block_size) return false;

    if (out_frames) *out_frames = frames;
    return true;
}
