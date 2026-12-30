#define GAME_AUDIO_EVENT_WAKE 1u
#define GAME_AUDIO_EVENT_STOP 2u

#ifdef TILEFINCH_PSP_VALIDATION_LOG
typedef struct {
    uint64_t cpu_us;
    uint64_t query_begin_us, query_end_us;
    uint32_t observer_us;
    bool valid;
} GameAudioCpuSample;

static GameAudioCpuSample game_audio_cpu_sample(void)
{
    GameAudioCpuSample result = {0};
    SceKernelThreadRunStatus status;
    memset(&status, 0, sizeof(status));
    status.size = sizeof(status);
    result.query_begin_us = (uint64_t) sceKernelGetSystemTimeWide();
    int rc = sceKernelReferThreadRunStatus(sceKernelGetThreadId(), &status);
    result.query_end_us = (uint64_t) sceKernelGetSystemTimeWide();
    result.observer_us = (uint32_t) (result.query_end_us - result.query_begin_us);
    result.valid = rc >= 0;
    if (result.valid)
        result.cpu_us = ((uint64_t) status.runClocks.hi << 32) | status.runClocks.low;
    return result;
}

static void game_audio_publish_block_metrics(uint32_t generation,
    const GameAudioBlockWork *work, GameAudioCpuSample before,
    GameAudioCpuSample mixed, GameAudioCpuSample submitted,
    uint32_t output_frame, int output_result, bool work_counted)
{
    if (!atomic_load_explicit(&game_audio_validation_mix_enabled, memory_order_acquire))
        return;
    if (generation != atomic_load_explicit(&game_audio_validation_mix_generation, memory_order_acquire))
        return;
    bool expected = false;
    /* Never block the audio thread for a diagnostic reader. */
    if (!atomic_compare_exchange_strong_explicit(&game_audio_validation_metrics_owned,
            &expected, true, memory_order_acquire, memory_order_relaxed)) {
        atomic_fetch_add_explicit(&game_audio_validation_dropped_blocks, 1u, memory_order_relaxed);
        return;
    }
    if (generation != atomic_load_explicit(&game_audio_validation_mix_generation, memory_order_acquire)) {
        atomic_store_explicit(&game_audio_validation_metrics_owned, false, memory_order_release);
        return;
    }
    TilefinchGameAudioMixMetrics *m = &game_audio_validation_metrics;
    bool valid = before.valid && mixed.valid && submitted.valid
        && before.cpu_us <= mixed.cpu_us && mixed.cpu_us <= submitted.cpu_us
        && before.query_begin_us <= before.query_end_us
        && before.query_end_us <= mixed.query_begin_us
        && mixed.query_begin_us <= mixed.query_end_us
        && mixed.query_end_us <= submitted.query_begin_us
        && submitted.query_begin_us <= submitted.query_end_us;
    TilefinchGameAudioBlockRecord record = {
        .begin_before_us = before.query_begin_us, .begin_after_us = before.query_end_us,
        .mixed_before_us = mixed.query_begin_us, .mixed_after_us = mixed.query_end_us,
        .submitted_before_us = submitted.query_begin_us, .submitted_after_us = submitted.query_end_us,
        .begin_cpu_us = before.cpu_us, .mixed_cpu_us = mixed.cpu_us,
        .submitted_cpu_us = submitted.cpu_us,
        .output_frame = output_frame, .frames = TILEFINCH_GAME_AUDIO_OUTPUT_FRAMES,
        .silent = work->silent, .audible = work->audible,
        .constant = work->constant, .automated = work->automated,
        .fast_forwarded = work->fast_forwarded,
        .output_result = output_result, .clocks_valid = valid,
        .work_counted = work_counted
    };
    game_audio_validation_store_block(&record);
    m->observer_us += before.observer_us + mixed.observer_us + submitted.observer_us;
    if (!valid) {
        m->failed_clock_samples++;
    } else {
        uint32_t mix = (uint32_t) (mixed.cpu_us - before.cpu_us);
        uint32_t output = (uint32_t) (submitted.cpu_us - mixed.cpu_us);
        m->blocks++;
        m->mix_cpu_us += mix;
        m->output_cpu_us += output;
        if (mix > m->mix_cpu_max_us) m->mix_cpu_max_us = mix;
        if (output > m->output_cpu_max_us) m->output_cpu_max_us = output;
        uint32_t bin = mix / 100u;
        if (bin >= TILEFINCH_GAME_AUDIO_CPU_HISTOGRAM_BINS)
            bin = TILEFINCH_GAME_AUDIO_CPU_HISTOGRAM_BINS - 1u;
        m->mix_cpu_histogram[bin]++;
        m->silent_samples += work->silent;
        m->audible_samples += work->audible;
        m->constant_samples += work->constant;
        m->automated_samples += work->automated;
        m->fast_forwarded_samples += work->fast_forwarded;
    }
    atomic_store_explicit(&game_audio_validation_metrics_owned, false, memory_order_release);
}
#endif

static bool game_audio_any_voice(TilefinchGameAudio *audio)
{
    for (size_t i = 0; i < TILEFINCH_GAME_AUDIO_VOICE_LIMIT; i++) {
        if (atomic_load_explicit(
                &audio->voices[i].active, memory_order_acquire) == 1u)
            return true;
    }
    return false;
}


static int game_audio_thread(SceSize argument_size, void *arguments)
{
    psp_fpu_mask_exceptions();
    TilefinchGameAudio *audio = NULL;
    if (arguments != NULL && argument_size == sizeof(audio))
        memcpy(&audio, arguments, sizeof(audio));
    if (audio == NULL) return -1;
    int16_t *block = audio->output_block;
    while (!atomic_load_explicit(&audio->stop, memory_order_acquire)) {
        if (atomic_load_explicit(&audio->suspended, memory_order_acquire)
            || !game_audio_any_voice(audio)) {
            uint32_t bits = 0;
            int status = sceKernelWaitEventFlag(
                audio->event, GAME_AUDIO_EVENT_WAKE | GAME_AUDIO_EVENT_STOP,
                PSP_EVENT_WAITOR | PSP_EVENT_WAITCLEAR, &bits, NULL);
            if (status < 0 || (bits & GAME_AUDIO_EVENT_STOP) != 0) break;
            continue;
        }
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        bool measure = atomic_load_explicit(&game_audio_validation_mix_enabled, memory_order_acquire);
        uint32_t measure_generation = atomic_load_explicit(
            &game_audio_validation_mix_generation, memory_order_acquire);
        GameAudioCpuSample before = {0}, mixed = {0}, submitted = {0};
        uint32_t measured_output_frame = measure ? atomic_load_explicit(
            &audio->output_frame, memory_order_acquire) : 0u;
        if (measure) before = game_audio_cpu_sample();
#endif
        uint64_t render_ns = tilefinch_platform_monotonic_time_ns();
        (void) tilefinch_game_audio_mix(
            audio, block, TILEFINCH_GAME_AUDIO_OUTPUT_FRAMES);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        if (measure) mixed = game_audio_cpu_sample();
#endif
        int output_volume = PSP_AUDIO_VOLUME_MAX;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        if (atomic_load_explicit(&game_audio_validation_muted, memory_order_relaxed))
            output_volume = 0;
#endif
        uint64_t submit_ns = tilefinch_platform_monotonic_time_ns();
        sceKernelDcacheWritebackRange(block, sizeof(audio->output_block));
        int output_result = sceAudioOutputBlocking(audio->channel, output_volume, block);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        if (measure) {
            submitted = game_audio_cpu_sample();
            game_audio_publish_block_metrics(measure_generation, &audio->validation_work,
                before, mixed, submitted, measured_output_frame, output_result,
                audio->validation_work_counted);
        }
#endif
        if (output_result < 0) break;
        int pending = sceAudioGetChannelRestLen(audio->channel);
        game_audio_publish_timing(audio, render_ns, submit_ns,
                                 tilefinch_platform_monotonic_time_ns(), pending);
    }
    atomic_store_explicit(&audio->worker_exited, true, memory_order_release);
    return 0;
}

static void game_audio_platform_suspend(TilefinchGameAudio *audio);

/* Cap Web Audio across all realms (top-level + iframes) so untrusted frames
   cannot exhaust all 8 PSP hardware audio channels and starve native media. */
#define GAME_AUDIO_MAX_PROCESS_CHANNELS 2u
static _Atomic unsigned game_audio_active_channels;

static bool game_audio_claim_channel_quota(void)
{
    unsigned current = atomic_load_explicit(
        &game_audio_active_channels, memory_order_relaxed);
    while (current < GAME_AUDIO_MAX_PROCESS_CHANNELS) {
        if (atomic_compare_exchange_weak_explicit(
                &game_audio_active_channels, &current, current + 1u,
                memory_order_acq_rel, memory_order_relaxed))
            return true;
    }
    return false;
}

static void game_audio_release_channel_quota(void)
{
    unsigned current = atomic_load_explicit(
        &game_audio_active_channels, memory_order_relaxed);
    while (current > 0u) {
        if (atomic_compare_exchange_weak_explicit(
                &game_audio_active_channels, &current, current - 1u,
                memory_order_acq_rel, memory_order_relaxed))
            return;
    }
}

static bool game_audio_platform_start(TilefinchGameAudio *audio)
{
    if (audio->dma_abandoned) return false;
    /* A device output fault can end the worker without a browser-thread
       command. Reap that completed generation before creating a replacement;
       a nonnegative SceUID alone does not prove that a thread is live. */
    if (audio->thread >= 0
        && atomic_load_explicit(
               &audio->worker_exited, memory_order_acquire)) {
        game_audio_platform_suspend(audio);
        if (audio->dma_abandoned) return false;
    }
    if (audio->thread >= 0) return true;
    if (!game_audio_claim_channel_quota()) return false;
    audio->channel = sceAudioChReserve(
        PSP_AUDIO_NEXT_CHANNEL, TILEFINCH_GAME_AUDIO_OUTPUT_FRAMES,
        PSP_AUDIO_FORMAT_STEREO);
    if (audio->channel < 0) {
        game_audio_release_channel_quota();
        return false;
    }
    audio->event = sceKernelCreateEventFlag(
        "tilefinch_game_audio", 0, 0, NULL);
    if (audio->event < 0) goto fail;
    audio->thread = sceKernelCreateThread(
        "tilefinch_game_audio", game_audio_thread,
        TILEFINCH_PSP_THREAD_PRIORITY_AUDIO, 8u * 1024u,
        PSP_THREAD_ATTR_USER, NULL);
    if (audio->thread < 0) goto fail;
    TilefinchGameAudio *argument = audio;
    atomic_store_explicit(&audio->worker_exited, false, memory_order_release);
    /* A resumed context retains its last exposed pair until this new
       channel accepts output; never reinterpret the old channel's block. */
    atomic_store_explicit(&audio->timing_sequence, 0u, memory_order_release);
    if (sceKernelStartThread(
            audio->thread, sizeof(argument), &argument) < 0) goto fail;
    return true;
fail:
    if (audio->thread >= 0) {
        sceKernelDeleteThread(audio->thread);
        audio->thread = -1;
    }
    if (audio->event >= 0) {
        sceKernelDeleteEventFlag(audio->event);
        audio->event = -1;
    }
    if (audio->channel >= 0) {
        if (sceAudioChRelease(audio->channel) >= 0)
            game_audio_release_channel_quota();
        else audio->dma_abandoned = true;
        audio->channel = -1;
    }
    return false;
}

static void game_audio_platform_wake(TilefinchGameAudio *audio)
{
    if (audio->event >= 0)
        (void) sceKernelSetEventFlag(audio->event, GAME_AUDIO_EVENT_WAKE);
}
static void game_audio_platform_suspend(TilefinchGameAudio *audio)
{
    if (audio->thread < 0) return;
    atomic_store_explicit(&audio->stop, true, memory_order_release);
    if (audio->event >= 0)
        (void) sceKernelSetEventFlag(audio->event, GAME_AUDIO_EVENT_STOP);
    int waited = psp_thread_wait_end_bounded(audio->thread, 500000u);
    if (waited >= 0) {
        (void) sceKernelDeleteThread(audio->thread);
    } else {
        (void) sceKernelTerminateDeleteThread(audio->thread);
        uint32_t epoch = atomic_load_explicit(
            &audio->mix_epoch, memory_order_relaxed);
        if ((epoch & 1u) != 0u) {
            atomic_store_explicit(
                &audio->mix_epoch, epoch + 1u, memory_order_release);
        }
        for (size_t i = 0; i < TILEFINCH_GAME_AUDIO_VOICE_LIMIT; i++) {
            uint32_t state = atomic_load_explicit(
                &audio->voices[i].active, memory_order_acquire);
            if (state == 3u || state == 4u) {
                atomic_store_explicit(
                    &audio->voices[i].active, 5u, memory_order_release);
            }
        }
    }
    audio->thread = -1;
    if (audio->event >= 0) (void) sceKernelDeleteEventFlag(audio->event);
    audio->event = -1;
    if (audio->channel >= 0) {
        for (unsigned attempt = 0; attempt < 20u; attempt++) {
            int rest = sceAudioGetChannelRestLen(audio->channel);
            if (rest <= 0 && sceAudioChRelease(audio->channel) >= 0) {
                game_audio_release_channel_quota();
                audio->channel = -1;
                break;
            }
            sceKernelDelayThread(5000);
        }
        if (audio->channel >= 0) {
            if (sceAudioChRelease(audio->channel) >= 0)
                game_audio_release_channel_quota();
            else audio->dma_abandoned = true;
            audio->channel = -1;
        }
    }
    atomic_store_explicit(&audio->stop, false, memory_order_release);
    atomic_store_explicit(&audio->worker_exited, false, memory_order_release);
}
