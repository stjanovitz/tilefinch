/* Optional local player. The shell, never the page or demuxer, chooses
   the file. Decode a few packets per pump, never wait for a future PTS. */
#include "player.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>

enum {
    MAX_FILE_BYTES = 256 * 1024 * 1024, MAX_SAMPLES = 8192, MAX_QUEUE = 6,
    MAX_MS = 24 * 3600 * 1000, IO_CHUNK = 32768
};

struct Decoder {
    SDL_IOStream *file;
    void *owned;
    AVIOContext *io;
    AVFormatContext *format;
    AVCodecContext *video, *audio;
    int video_index, audio_index;
    AVPacket *packet;
    AVFrame *frame, *picture[MAX_QUEUE];
    unsigned head, queued;
    SDL_Texture *texture;
    SDL_AudioStream *sink;
    SwrContext *convert;
    int16_t pcm[MAX_SAMPLES * 2];
    uint64_t offset, started, seek_ms, probe_deadline;
    bool eof, started_audio, draining_video, draining_audio, flushed;
};

static int read_local(void *user, uint8_t *buf, int len)
{
    size_t n = SDL_ReadIO(user, buf, (size_t)len);
    if (n) return (int)n;
    return SDL_GetIOStatus(user) == SDL_IO_STATUS_EOF ? AVERROR_EOF : AVERROR(EIO);
}

static int64_t seek_local(void *user, int64_t n, int whence)
{
    whence &= ~AVSEEK_FORCE;
    if (whence == AVSEEK_SIZE) return SDL_GetIOSize(user);
    SDL_IOWhence w = whence == SEEK_SET ? SDL_IO_SEEK_SET :
        whence == SEEK_CUR ? SDL_IO_SEEK_CUR : SDL_IO_SEEK_END;
    return SDL_SeekIO(user, n, w);
}

static int refuse_child(AVFormatContext *fmt, AVIOContext **io, const char *url,
                        int flags, AVDictionary **opts)
{
    (void)fmt; (void)io; (void)url; (void)flags; (void)opts;
    return AVERROR(EACCES);
}

static int stop_probe(void *user)
{
    Decoder *d = user;
    return d->probe_deadline && SDL_GetTicks() >= d->probe_deadline;
}

void player_stop(void *context, uint64_t request)
{
    DesktopPlayer *p = context;
    Decoder *d = p->decoder;
    if (!d || request != p->request) return;
    if (d->texture) SDL_DestroyTexture(d->texture);
    if (d->sink) SDL_DestroyAudioStream(d->sink);
    swr_free(&d->convert);
    av_packet_free(&d->packet);
    av_frame_free(&d->frame);
    for (unsigned i = 0; i < MAX_QUEUE; i++) av_frame_free(&d->picture[i]);
    avcodec_free_context(&d->audio);
    avcodec_free_context(&d->video);
    avformat_close_input(&d->format);
    if (d->io) av_freep(&d->io->buffer);
    avio_context_free(&d->io);
    if (d->file) SDL_CloseIO(d->file);
    SDL_free(d->owned);
    SDL_free(d);
    /* Replacement dispatch stops the previous source before opening the
       next one. Keep only the synchronous borrow for that command. */
    *p = (DesktopPlayer){.dirty = true, .pending = p->pending, .pending_size = p->pending_size};
}

static bool open_track(Decoder *d, int stream, AVCodecContext **out)
{
    if (stream < 0) return stream == AVERROR_STREAM_NOT_FOUND;
    AVCodecParameters *info = d->format->streams[stream]->codecpar;
    const AVCodec *codec = avcodec_find_decoder(info->codec_id);
    if (!codec || !(*out = avcodec_alloc_context3(codec))) return false;
    AVCodecContext *ctx = *out;
    if (avcodec_parameters_to_context(ctx, info) < 0) return false;
    ctx->thread_count = 1;
    ctx->max_pixels = 1920 * 1088;
    ctx->pkt_timebase = d->format->streams[stream]->time_base;
    if (avcodec_open2(ctx, codec, NULL) < 0) return false;
    if (ctx->codec_type == AVMEDIA_TYPE_VIDEO) {
        if (ctx->width < 1 || ctx->width > 1920 || ctx->height < 1 || ctx->height > 1088)
            return false;
        for (unsigned i = 0; i < MAX_QUEUE; i++)
            if (!(d->picture[i] = av_frame_alloc())) return false;
        return true;
    }
    SDL_AudioSpec spec = {.freq = ctx->sample_rate, .channels = 2, .format = SDL_AUDIO_S16};
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    if (ctx->ch_layout.nb_channels < 1 || ctx->ch_layout.nb_channels > 8 ||
        spec.freq < 8000 || spec.freq > 96000 ||
        swr_alloc_set_opts2(&d->convert, &stereo, AV_SAMPLE_FMT_S16, spec.freq,
            &ctx->ch_layout, ctx->sample_fmt, spec.freq, 0, NULL) < 0 ||
        swr_init(d->convert) < 0 ||
        (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO))) return false;
    d->sink = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    return d->sink != NULL;
}

static bool open_stream(DesktopPlayer *p, const char *path, const void *data, size_t size)
{
    if (p->decoder) return false;
    Decoder *d = SDL_calloc(1, sizeof(*d));
    if (!d) return false;
    /* Metadata and rejected references aren't suitable diagnostic output. */
    av_log_set_level(AV_LOG_QUIET);
    *p = (DesktopPlayer){.decoder = d, .dirty = true};
    if (data) {
        p->inline_audio = true;
        d->owned = SDL_malloc(size);
        if (!d->owned) goto fail;
        SDL_memcpy(d->owned, data, size);
        d->file = SDL_IOFromConstMem(d->owned, size);
    } else d->file = SDL_IOFromFile(path, "rb");
    d->format = avformat_alloc_context();
    d->packet = av_packet_alloc();
    d->frame = av_frame_alloc();
    if (!d->file || !d->format || !d->packet || !d->frame) goto fail;
    uint8_t *buffer = av_malloc(IO_CHUNK);
    if (!buffer) goto fail;
    d->io = avio_alloc_context(buffer, IO_CHUNK, 0, d->file, read_local, NULL, seek_local);
    if (!d->io) { av_free(buffer); goto fail; }
    d->format->pb = d->io;
    d->format->flags |= AVFMT_FLAG_CUSTOM_IO;
    d->format->io_open = refuse_child;
    d->probe_deadline = SDL_GetTicks() + 1500;
    d->format->interrupt_callback = (AVIOInterruptCB){stop_probe, d};
    d->format->max_streams = 16;
    d->format->probesize = 1024 * 1024;
    d->format->max_analyze_duration = AV_TIME_BASE;
    d->format->format_whitelist = av_strdup(data ? "wav,mp3,ogg" :
        "mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,wav,mp3,ogg");
    d->format->protocol_whitelist = av_strdup("");
    if (!d->format->format_whitelist || !d->format->protocol_whitelist ||
        avformat_open_input(&d->format, NULL, NULL, NULL) < 0 ||
        avformat_find_stream_info(d->format, NULL) < 0 || stop_probe(d) ||
        d->format->duration <= 0 || d->format->duration > MAX_MS * (int64_t)1000) goto fail;
    d->probe_deadline = 0;
    p->duration_ms = (uint64_t)(d->format->duration + 999) / 1000;
    d->video_index = data ? AVERROR_STREAM_NOT_FOUND :
        av_find_best_stream(d->format, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (d->video_index >= 0 &&
        d->format->streams[d->video_index]->disposition & AV_DISPOSITION_ATTACHED_PIC)
        d->video_index = AVERROR_STREAM_NOT_FOUND;
    d->audio_index = av_find_best_stream(d->format, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if ((d->audio_index < 0 && d->video_index < 0) ||
        !open_track(d, d->video_index, &d->video) ||
        !open_track(d, d->audio_index, &d->audio)) goto fail;
    d->started = SDL_GetTicks();
    return true;
fail:
    player_stop(p, 0);
    return false;
}

bool player_open(DesktopPlayer *p, const char *path)
{
    SDL_PathInfo info;
    return path && SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE &&
        info.size && info.size <= MAX_FILE_BYTES && open_stream(p, path, NULL, 0);
}

bool player_pause(DesktopPlayer *p, bool pause)
{
    Decoder *d = p->decoder;
    if (p->paused == pause) return true;
    if (d->sink && d->started_audio && !(pause ? SDL_PauseAudioStreamDevice(d->sink)
                                              : SDL_ResumeAudioStreamDevice(d->sink))) return false;
    d->started = SDL_GetTicks();
    d->offset = p->position_ms;
    p->paused = pause;
    p->dirty = true;
    return true;
}

bool player_seek(DesktopPlayer *p, uint64_t ms)
{
    Decoder *d = p->decoder;
    ms = SDL_min(ms, p->duration_ms);
    int64_t start = d->format->start_time;
    if (start == AV_NOPTS_VALUE) start = 0;
    if (start > INT64_MAX - (int64_t)ms * 1000 ||
        av_seek_frame(d->format, -1, start + (int64_t)ms * 1000, AVSEEK_FLAG_BACKWARD) < 0)
        return false;
    if (d->video) avcodec_flush_buffers(d->video);
    if (d->audio) {
        avcodec_flush_buffers(d->audio);
        if (!SDL_PauseAudioStreamDevice(d->sink) || !SDL_ClearAudioStream(d->sink) ||
            swr_init(d->convert) < 0) return false;
        d->started_audio = false;
    }
    for (unsigned i = 0; i < d->queued; i++)
        av_frame_unref(d->picture[(d->head+i) % MAX_QUEUE]);
    d->queued = 0;
    d->eof = d->draining_audio = d->draining_video = d->flushed = false;
    d->started = SDL_GetTicks();
    d->seek_ms = d->offset = p->position_ms = ms;
    p->dirty = true;
    return true;
}

bool player_command(void *context, const TilefinchEvent *event, uint64_t previous)
{
    DesktopPlayer *p = context;
    if (!previous && p->pending && !open_stream(p, NULL, p->pending, p->pending_size))
        return false;
    if (!p->decoder || previous != p->request) return false;
    bool ok = event->command == TILEFINCH_MEDIA_SEEK
        ? event->seconds >= 0 && event->seconds <= MAX_MS / 1000 &&
          player_seek(p, (uint64_t)(event->seconds * 1000))
        : player_pause(p, event->command != TILEFINCH_MEDIA_PLAY);
    if (ok) p->request = event->request_id;
    return ok;
}

static int64_t timestamp(Decoder *d, AVFrame *frame, int stream)
{
    int64_t stamp = frame->best_effort_timestamp, origin = d->format->start_time;
    if (stamp == AV_NOPTS_VALUE) return (int64_t)d->seek_ms;
    int64_t ms = av_rescale_q(stamp, d->format->streams[stream]->time_base, (AVRational){1,1000});
    return av_sat_sub64(ms, origin == AV_NOPTS_VALUE ? 0 : origin / 1000);
}

/* One packet can produce several frames, including when draining at EOF.
   Resume receive before consuming any more input once the queue frees up. */
static bool pump(DesktopPlayer *p)
{
    Decoder *d = p->decoder;
    if (!d->draining_audio && !d->draining_video) {
        int err = av_read_frame(d->format, d->packet);
        if (err == AVERROR_EOF) {
            d->eof = true;
            if (d->audio && avcodec_send_packet(d->audio, NULL) < 0) return false;
            if (d->video && avcodec_send_packet(d->video, NULL) < 0) return false;
            d->draining_video = d->video != NULL;
            d->draining_audio = d->audio != NULL;
        } else {
            if (err < 0) return false;
            d->draining_video = d->packet->stream_index == d->video_index;
            d->draining_audio = d->packet->stream_index == d->audio_index;
            AVCodecContext *track = d->draining_video ? d->video : d->draining_audio ? d->audio : NULL;
            if (track) err = avcodec_send_packet(track, d->packet);
            av_packet_unref(d->packet);
            return err >= 0;
        }
    }
    bool video = d->draining_video;
    AVCodecContext *track = video ? d->video : d->audio;
    AVFrame *frame = d->frame;
    int err = avcodec_receive_frame(track, frame);
    if (err == AVERROR(EAGAIN) || err == AVERROR_EOF) {
        if (video) d->draining_video = false;
        else d->draining_audio = false;
        return true;
    }
    if (err < 0) return false;
    int64_t ms = timestamp(d, frame, video ? d->video_index : d->audio_index);
    if (ms > (int64_t)p->duration_ms + 1000) return false;
    if (video) {
        if (frame->format != AV_PIX_FMT_YUV420P || frame->width > 1920 || frame->height > 1088)
            return false;
        if (ms >= (int64_t)d->seek_ms) {
            av_frame_move_ref(d->picture[(d->head + d->queued) % MAX_QUEUE], frame);
            d->queued++;
        }
    } else {
        if (frame->nb_samples > MAX_SAMPLES || frame->sample_rate != track->sample_rate ||
            frame->format != track->sample_fmt ||
            av_channel_layout_compare(&frame->ch_layout, &track->ch_layout) != 0) return false;
        uint8_t *pcm = (uint8_t *)d->pcm;
        int n = swr_convert(d->convert, &pcm, MAX_SAMPLES,
                            (const uint8_t **)frame->extended_data, frame->nb_samples);
        if (n < 0) return false;
        int64_t cut = SDL_clamp(ms, -1000, (int64_t)d->seek_ms);
        int skip = (int)SDL_min(n, ((int64_t)d->seek_ms - cut) * track->sample_rate / 1000);
        if (skip < n) {
            if (!SDL_PutAudioStreamData(d->sink, d->pcm + 2 * skip, (n - skip) * 4)) return false;
            p->audio_blocks++;
        }
    }
    av_frame_unref(frame);
    return true;
}

static bool present(DesktopPlayer *p, SDL_Renderer *renderer)
{
    Decoder *d = p->decoder;
    AVFrame *f = d->picture[d->head];
    if (!d->texture)
        d->texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING,
                                       f->width, f->height);
    if (!d->texture || d->texture->w != f->width || d->texture->h != f->height ||
        !SDL_UpdateYUVTexture(d->texture, NULL, f->data[0], f->linesize[0], f->data[1],
                             f->linesize[1], f->data[2], f->linesize[2])) return false;
    av_frame_unref(f);
    d->head = (d->head + 1) % MAX_QUEUE;
    d->queued--;
    p->frames++;
    p->dirty = true;
    return true;
}

TilefinchPlayerState player_tick(DesktopPlayer *p, SDL_Renderer *renderer)
{
    Decoder *d = p->decoder;
    uint64_t now = SDL_GetTicks();
    if (!p->paused) p->position_ms = SDL_min(p->duration_ms, d->offset + now - d->started);
    for (int i = 0; i < 64 && SDL_GetTicks() - now < 6; i++) {
        if (d->queued && (p->position_ms == p->duration_ms ||
            timestamp(d, d->picture[d->head], d->video_index) <= (int64_t)p->position_ms)) {
            if (!present(p, renderer)) return TILEFINCH_PLAYER_FAILED;
        } else if ((d->eof && !d->draining_audio && !d->draining_video) || d->queued == MAX_QUEUE ||
                   (d->sink && SDL_GetAudioStreamQueued(d->sink) >= d->audio->sample_rate)) break;
        else if (!pump(p)) return TILEFINCH_PLAYER_FAILED;
    }
    if (d->eof && d->sink && !d->draining_audio && !d->flushed) {
        if (!SDL_FlushAudioStream(d->sink)) return TILEFINCH_PLAYER_FAILED;
        d->flushed = true;
    }
    if (p->paused) return TILEFINCH_PLAYER_PAUSED;
    if (d->sink && !d->started_audio && SDL_GetAudioStreamQueued(d->sink)) {
        if (!SDL_ResumeAudioStreamDevice(d->sink)) return TILEFINCH_PLAYER_FAILED;
        d->started_audio = true;
    }
    if (d->eof && !d->draining_audio && !d->draining_video &&
        (!d->queued || p->position_ms == p->duration_ms) &&
        (!d->sink || SDL_GetAudioStreamQueued(d->sink) <= 0)) {
        if ((d->video && !p->frames) || (d->audio && !p->audio_blocks)) return TILEFINCH_PLAYER_FAILED;
        if (p->position_ms >= p->duration_ms) return TILEFINCH_PLAYER_ENDED;
    }
    return TILEFINCH_PLAYER_PLAYING;
}

bool player_paint(DesktopPlayer *p, SDL_Renderer *renderer, int width, int height)
{
    SDL_Texture *t = p->decoder->texture;
    if (!SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255) || !SDL_RenderClear(renderer)) return false;
    if (t) {
        float scale = SDL_min((float)width / t->w, (float)height / t->h);
        SDL_FRect rect = {(width - t->w * scale) / 2, (height - t->h * scale) / 2,
                          t->w * scale, t->h * scale};
        if (!SDL_RenderTexture(renderer, t, NULL, &rect)) return false;
    }
    SDL_FRect progress = {0, height - 3, (float)width * p->position_ms / p->duration_ms, 3};
    return SDL_SetRenderDrawColor(renderer, 50, 152, 255, 255) &&
           SDL_RenderFillRect(renderer, &progress) &&
           SDL_RenderDebugText(renderer, 10, height - 18, p->paused ?
               "Paused  Space: resume  Left/Right: seek  Esc: close" :
               "Playing  Space: pause  Left/Right: seek  Esc: close");
}
