/* The API permits one non-reentrant owner. Workers never see an owner
   turn. A nested engine pump borrows it only until the SDK call returns. */
_Thread_local TfTurn *tf_turn;

static void turn_sample(TilefinchTurnPhase next)
{
    TfTurn *t = tf_turn;
    TilefinchTurnReport *r = t->report;
    if (r->stop == TILEFINCH_TURN_CLOCK_FAULT) return;
    uint64_t now = tilefinch_platform_monotonic_time_us();
    if (now < t->last) {
        r->stop = TILEFINCH_TURN_CLOCK_FAULT;
        return;
    }
    uint64_t interval = now - t->last;
    if (interval > r->longest_interval_us) {
        r->longest_interval_us = interval;
        r->longest_phase = t->phase;
    }
    r->phase_us[t->phase] += interval;
    t->phase = next;
    t->last = now;
    r->elapsed_us = now - t->start;
    if (r->elapsed_us >= t->options.budget_us) {
        r->overrun_us = r->elapsed_us - t->options.budget_us;
        if (r->stop == TILEFINCH_TURN_COMPLETE) r->stop = TILEFINCH_TURN_TIME;
    }
}

unsigned tf_turn_remaining(void)
{
    return tf_turn->report->stop == TILEFINCH_TURN_COMPLETE
        ? tf_turn->options.budget_us - (unsigned)tf_turn->report->elapsed_us : 0;
}

bool tf_turn_admit(TilefinchTurnPhase phase)
{
    TfTurn *t = tf_turn;
    if (t->report->stop != TILEFINCH_TURN_COMPLETE) return false;
    if (t->options.input_pending && t->options.input_pending(t->options.user))
        t->report->stop = TILEFINCH_TURN_INPUT;
    turn_sample(phase);
    return t->report->stop == TILEFINCH_TURN_COMPLETE;
}

/* Rotate a missed transfer ahead of the next page turn. Never take two
   early slots in succession: a slow service must not starve the page. */
enum { TURN_CAPTIONS = 1, TURN_TRANSFER = 2 };
static void turn_service(TilefinchView *v, unsigned kind)
{
    if (kind == TURN_CAPTIONS) {
        if (!v->media.builder || !current_player(v, v->media.player)) return;
    } else if (!file_download_active(v->library.transfer, NULL)) return;
    if (!tf_turn_admit(TILEFINCH_PHASE_SERVICES)) {
        if (!v->service_due) v->service_due = kind;
    } else if (kind == TURN_CAPTIONS) pump_captions(v);
    else (void)tilefinch_view_pump_download(v);
}

TilefinchStep tilefinch_view_step_budgeted(TilefinchView *v, unsigned elapsed_ms,
    const TilefinchTurnOptions *options, TilefinchTurnReport *r)
{
    /* A refused or empty turn answers as an idle step would, so a host
       that ignores report.stop still sleeps instead of spinning. */
    TilefinchStep hold = {.next_wakeup_ms = TILEFINCH_MAX_STEP_MS};
    if (!tf_turn && active(v))
        hold.navigation = v->load.split_load ? TILEFINCH_NAV_LOADING : v->load.status;
    if (!r || r->struct_size != sizeof(*r)) return hold;
    *r = (TilefinchTurnReport){.struct_size=sizeof(*r), .stop=TILEFINCH_TURN_INVALID};
    if (!options || options->struct_size != sizeof(*options) || tf_turn ||
        !active(v) || v->load.split_load) return hold;
    r->stop = TILEFINCH_TURN_TIME;
    if (!options->budget_us) return hold;
    uint64_t now = tilefinch_platform_monotonic_time_us();
    TfTurn turn = {.options=*options, .report=r, .start=now, .last=now};
    tf_turn = &turn;
    r->stop = TILEFINCH_TURN_COMPLETE;
    if (tf_turn_admit(TILEFINCH_PHASE_SETUP)) {
        r->advanced = true;
        hold = tilefinch_view_step(v, elapsed_ms);
        r->document = v->display.reported_document;
        r->input_id = options->input_id;
        turn_sample(TILEFINCH_PHASE_REPORT);
        if (hold.paint == TILEFINCH_PAINT_READY && r->stop != TILEFINCH_TURN_CLOCK_FAULT) {
            if (!++v->turn_frame) ++v->turn_frame;
            r->frame_sequence = v->turn_frame;
            r->ready_us = turn.last;
        }
        if (r->stop != TILEFINCH_TURN_COMPLETE) hold.next_wakeup_ms = 0;
    }
    tf_turn = NULL;
    return hold;
}

uint64_t tilefinch_view_clock_us(const TilefinchView *v)
{
    return active(v) ? tilefinch_platform_monotonic_time_us() : 0;
}

bool tilefinch_input_latency(const TilefinchTurnReport *r,
    const TilefinchPresentation *p, TilefinchLatency *out)
{
    if (!out || !p || !r || r->struct_size != sizeof(*r) || !r->advanced ||
        !r->input_id || p->input_id != r->input_id || !r->document ||
        p->document != r->document || !r->frame_sequence ||
        p->frame_sequence != r->frame_sequence || p->dispatch_us < p->arrival_us ||
        p->handled_us < p->dispatch_us || r->ready_us < p->handled_us ||
        p->submitted_us < r->ready_us || p->presented_us < p->submitted_us) return false;
    *out = (TilefinchLatency){
        p->dispatch_us - p->arrival_us, p->handled_us - p->dispatch_us,
        r->ready_us - p->handled_us, p->submitted_us - r->ready_us,
        p->presented_us - p->submitted_us, p->presented_us - p->arrival_us};
    return true;
}
