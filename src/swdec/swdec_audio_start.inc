/* Both playback modes own the arena until shutdown, even if setup only
   finishes partway. A thread ID likewise belongs to destroy on start failure. */
static bool swdec_setup_audio(PspSwdecBackend *backend)
{
    if (backend->audio_packets == NULL || backend->aux_arena == NULL) return false;
    backend->api->bind_aux_arena(backend->aux_arena, backend->aux_arena_bytes);
    backend->audio_arena_bound = true;
    return backend->api->audio_setup() == 0;
}

static bool swdec_start_audio_worker(PspSwdecBackend *backend)
{
    backend->audio_thread = sceKernelCreateThread(
        "TilefinchSwdecAudio", swdec_audio_main,
        TILEFINCH_PSP_THREAD_PRIORITY_AUDIO,
        SWDEC_AUDIO_STACK_BYTES, PSP_THREAD_ATTR_USER, NULL);
    if (backend->audio_thread < 0) return false;
    /* Publish before it can run: the audio worker outranks its owner. */
    swdec_audio_fence_set_thread(&backend->audio_fence, true);
    if (sceKernelStartThread(
            backend->audio_thread, sizeof(backend), &backend) < 0) {
        swdec_audio_fence_set_thread(&backend->audio_fence, false);
        return false;
    }
    backend->audio_started = true;
    return true;
}
