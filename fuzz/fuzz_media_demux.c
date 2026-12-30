/* Airlock LibFuzzer target: MP4 demuxer, H.264 SPS/avcC/AnnexB parsers,
   HLS playlist parser, and MP3 frame/ID3/VBR parser. Asserts zero budget
   leaks after every input. */
#include "fuzz_airlock.h"

#include "tilefinch/budget.h"
#include "tilefinch/media_hls.h"
#include "tilefinch/media_mp3.h"
#include "tilefinch/media_mp4.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const uint8_t *data;
    size_t size;
} FuzzRangeBuffer;

static bool fuzz_range_read(void *opaque, uint64_t offset,
                            void *destination, size_t length)
{
    const FuzzRangeBuffer *buffer = opaque;
    if (buffer == NULL || offset > buffer->size
        || length > buffer->size - (size_t) offset) {
        return false;
    }
    if (length != 0) memcpy(destination, buffer->data + offset, length);
    return true;
}

int tilefinch_fuzz_media_demux_one_input(const uint8_t *data, size_t size)
{
    if (size > 64u * 1024u) size = 64u * 1024u;
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);

    /* 1. MP4 container demuxer. */
    FuzzRangeBuffer buf = {.data = data, .size = size};
    MediaRangeReader reader = {
        .opaque = &buf,
        .length = size,
        .read = fuzz_range_read,
    };
    MediaMp4Limits limits = media_mp4_default_limits();
    limits.maximum_metadata_bytes = 256u * 1024u;
    limits.maximum_track_table_bytes = 256u * 1024u;
    limits.maximum_samples_per_track = 256u;
    char error[128] = {0};
    MediaMp4Demux *demux = media_mp4_open(
        &budget, &reader, &limits, error, sizeof(error));
    if (demux != NULL) {
        size_t tracks = media_mp4_track_count(demux);
        for (size_t i = 0; i < tracks && i < 8u; i++) {
            MediaMp4TrackInfo info = {0};
            if (media_mp4_track_info(demux, i, &info)
                && info.codec_config != NULL && info.codec_config_length != 0) {
                uint16_t w = 0, h = 0;
                uint8_t nal_size = 0;
                (void) media_h264_avcc_dimensions(
                    info.codec_config, info.codec_config_length,
                    &w, &h, &nal_size);
            }
        }
        MediaMp4Sample sample = {0};
        for (size_t n = 0; n < 4u && media_mp4_next_sample(demux, &sample);
             n++) {
            (void) media_mp4_sample_dts_us(&sample);
        }
        media_mp4_close(demux);
    }

    /* 2. H.264 SPS / avcC / AAC ESDS direct parsers. */
    if (size >= 4u) {
        uint16_t w = 0, h = 0;
        uint8_t nal_size = 0;
        MediaH264SpsReferences refs = {0};
        MediaAacStreamInfo aac = {0};
        (void) media_h264_sps_dimensions(data, size, &w, &h);
        (void) media_h264_avcc_dimensions(data, size, &w, &h, &nal_size);
        (void) media_h264_sps_references(data, size, &refs);
        (void) media_aac_esds_stream_info(data, size, &aac);
    }

    /* 3. HLS playlist parser. */
    MediaHlsPlaylist *playlist = media_hls_playlist_parse(
        &budget, "https://media.fuzz.test/live/master.m3u8",
        data, size, error, sizeof(error));
    if (playlist != NULL) {
        (void) media_hls_playlist_kind(playlist);
        (void) media_hls_playlist_is_live(playlist);
        media_hls_playlist_destroy(playlist);
    }

    /* 4. MP3 framing & ID3v2 / VBR parsers. */
    if (size >= 4u) {
        MediaMp3FrameHeader hdr = {0};
        (void) media_mp3_parse_header(data, &hdr);
        (void) media_mp3_id3v2_length(data, size);
        (void) media_mp3_sniff(data, size);
        MediaMp3VbrInfo vbr = {0};
        (void) media_mp3_vbr_info(data, size, &hdr, &vbr);
    }

    if (budget.current != 0) {
        fprintf(stderr, "fuzz_media_demux leak: budget.current=%zu\n",
                budget.current);
        abort();
    }
    return 0;
}

#ifndef TILEFINCH_FUZZ_COMBINED_SMOKE
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return tilefinch_fuzz_media_demux_one_input(data, size);
}
#endif
