static int image_decode_worker_main(SceSize argument_size, void *arguments)
{
    psp_fpu_mask_exceptions();
    ImageDecodeWorker *worker = NULL;
    if (arguments != NULL && argument_size == sizeof(worker))
        memcpy(&worker, arguments, sizeof(worker));
    if (worker == NULL) return -1;
    while (!atomic_load_explicit(
               &worker->stop_requested, memory_order_acquire)) {
        uint32_t bits = 0;
        int waited = sceKernelWaitEventFlag(
            worker->event, IMAGE_DECODE_WORKER_WAKE,
            PSP_EVENT_WAITOR | PSP_EVENT_WAITCLEAR, &bits, NULL);
        if (waited < 0) {
            atomic_store_explicit(
                &worker->failed, true, memory_order_release);
            /* result_status was initialized to IMAGE_DECODE_TRANSIENT_FAILURE
               before QUEUED was published; CAS prevents racing with FREE. */
            int expected = IMAGE_DECODE_WORKER_QUEUED;
            (void) atomic_compare_exchange_strong_explicit(
                &worker->state, &expected, IMAGE_DECODE_WORKER_READY,
                memory_order_acq_rel, memory_order_acquire);
            break;
        }
        if (atomic_load_explicit(
                &worker->stop_requested, memory_order_acquire)) break;
        if (atomic_load_explicit(
                &worker->state, memory_order_acquire)
            == IMAGE_DECODE_WORKER_QUEUED) {
            image_decode_worker_execute(worker);
        }
    }
    return 0;
}

static bool image_decode_psp_worker_start(ImageDecodeWorker *worker,
                                          Budget *budget)
{
    worker->event = -1;
    worker->thread = -1;
    if (!budget_reservation_acquire(
            &worker->stack_reservation, budget,
            BUDGET_CATEGORY_RESOURCE,
            IMAGE_DECODE_WORKER_STACK_BYTES)) return false;
    worker->event = sceKernelCreateEventFlag(
        "tilefinch_jpeg", PSP_EVENT_WAITSINGLE, 0, NULL);
    worker->thread = worker->event < 0 ? -1 : sceKernelCreateThread(
        "tilefinch_jpeg", image_decode_worker_main,
        TILEFINCH_PSP_THREAD_PRIORITY_IMAGE_DECODE,
        IMAGE_DECODE_WORKER_STACK_BYTES, PSP_THREAD_ATTR_USER, NULL);
    ImageDecodeWorker *pointer = worker;
    if (worker->event < 0 || worker->thread < 0
        || sceKernelStartThread(
               worker->thread, sizeof(pointer), &pointer) < 0) {
        if (worker->thread >= 0)
            (void) sceKernelDeleteThread(worker->thread);
        if (worker->event >= 0)
            (void) sceKernelDeleteEventFlag(worker->event);
        budget_reservation_release(&worker->stack_reservation);
        memset(worker, 0, sizeof(*worker));
        return false;
    }
    return true;
}

static bool image_decode_psp_worker_wake(ImageDecodeWorker *worker)
{
    return sceKernelSetEventFlag(
        worker->event, IMAGE_DECODE_WORKER_WAKE) >= 0;
}

static void image_decode_psp_worker_yield(void)
{
    /* The browser outranks the worker. Polling without yielding would
       prevent the cancelled decoder from finishing on hardware. */
    (void) sceKernelDelayThread(1000u);
}

static bool image_decode_psp_worker_stop(ImageDecodeWorker *worker)
{
    atomic_store_explicit(
        &worker->stop_requested, true, memory_order_release);
    (void) sceKernelSetEventFlag(worker->event, IMAGE_DECODE_WORKER_WAKE);
    if (psp_thread_wait_end_bounded(worker->thread, 2000000u) < 0)
        return false;
    (void) sceKernelDeleteThread(worker->thread);
    (void) sceKernelDeleteEventFlag(worker->event);
    return true;
}
