/* Session history and what follows a commit: back/forward and
   same-document URL commits, declarative refresh
   (declarative_refresh.inc) and the per-frame runtime advance with
   script-initiated navigation (runtime_advance.inc). Part of the
   navigation owner (src/navigation/navigation_internal.h). */

#include "navigation/navigation_internal.h"

#include "navigation/declarative_refresh.inc"

static void navigation_history_pack(NavigationPosition *slot, NavigationEntry *entry,
                         NavigationPosition *next)
{
    *slot = (NavigationPosition) {
        .next = next, .url = entry->url, .title = entry->title,
        .effective_url = entry->effective_url,
        .script_state = entry->script_state,
        .position = entry->script_history_position, .view = entry->view
    };
    entry->url = entry->title = entry->effective_url = NULL;
    entry->script_state = NULL;
}

/* Reserve both strings before changing either history stack. */
static bool history_entry_create(NavigationSession *session, NavigationEntry *entry,
                                 const char *url, const char *title, uint64_t document_id)
{
    *entry = (NavigationEntry) {
        .history_document_id = document_id,
        .url = navigation_bounded_copy(session->budget, url, NAVIGATION_URL_LIMIT),
        .title = navigation_bounded_copy(session->budget, title, NAVIGATION_TITLE_LIMIT)
    };
    if (entry->url && entry->title) return true;
    navigation_entry_destroy(session->budget, entry);
    return false;
}

static bool history_push_entry(NavigationSession *session, const char *url,
                               const char *title, uint64_t document_id, bool live)
{
    NavigationEntry entry;
    if (!history_entry_create(session, &entry, url, title, document_id)) return false;
    NavigationPage *page = &session->page;
    if (live && session->history_index + 1 == session->history_capacity
        && session->history_capacity < 64
        && navigation_entry_is_same_document(session, session->history)) {
        /* Retain a full window only when all its entries belong to this
           realm. Never move a detached redirect owner's private draft. */
        for (size_t i = 0; i < session->history_count; i++) {
            if (!navigation_entry_is_same_document(session, &session->history[i])
                || session->history[i].view_detached) {
                navigation_entry_destroy(session->budget, &entry);
                return false;
            }
        }
        NavigationPosition **tail = &page->earlier;
        size_t count = session->history_count;
        while (*tail && ++count < 64) tail = &(*tail)->next;
        NavigationPosition *slot = *tail;
        if (slot) {
            *tail = NULL;
            navigation_position_clear(session->budget, slot);
        } else {
            slot = budget_malloc_category(session->budget, BUDGET_CATEGORY_NAVIGATION,
                                          sizeof(*slot));
            if (!slot) {
                navigation_entry_destroy(session->budget, &entry);
                return false;
            }
        }
        navigation_history_pack(slot, session->history, page->earlier);
        page->earlier = slot;
    }
    if (live) navigation_positions_clear(session->budget, &page->later);
    /* Allocate the complete candidate before pruning forward history or
       evicting the oldest entry.  Allocation failure must leave the visible
       history cursor and every existing entry untouched. */
    if (session->history_count != 0
        && session->history_index + 1 < session->history_count) {
        for (size_t i = session->history_index + 1;
             i < session->history_count; i++) {
            navigation_entry_destroy(session->budget, &session->history[i]);
            session->history_pruned++;
        }
        session->history_count = session->history_index + 1;
    }
    if (session->history_count == session->history_capacity) {
        navigation_entry_destroy(session->budget, &session->history[0]);
        memmove(session->history, session->history + 1,
                (session->history_capacity - 1) * sizeof(*session->history));
        memset(&session->history[session->history_capacity - 1], 0,
               sizeof(*session->history));
        session->history_count--;
        if (session->history_index > 0) session->history_index--;
        session->history_pruned++;
    }
    session->history[session->history_count] = entry;
    session->history_index = session->history_count;
    session->history_count++;
    return true;
}

bool navigation_history_push(NavigationSession *session, const char *url,
                         const char *title, uint64_t document_id)
{
    return history_push_entry(session, url, title, document_id, false);
}

static bool navigation_history_push_live(NavigationSession *session, const char *url)
{
    return history_push_entry(session, url, session->page.document.title,
                              session->page.history_document_id,
                              session->page.runtime != NULL);
}

/* historyHandling "replace": the current entry becomes url/title (a fresh
   entry: no scroll, focus or form state). Allocates first, so a refusal
   leaves history untouched. */
bool navigation_history_replace_current(NavigationSession *session,
                                    const char *url, const char *title,
                                    uint64_t document_id)
{
    if (session->history_count == 0
        || session->history_index >= session->history_count)
        return navigation_history_push(session, url, title, document_id);
    NavigationEntry entry;
    if (!history_entry_create(session, &entry, url, title, document_id)) return false;
    navigation_entry_destroy(session->budget, &session->history[session->history_index]);
    session->history[session->history_index] = entry;
    return true;
}

/* Session history: back/forward, same-document URL commits and restores,
   fragment targets and scrolling, and scroll clamping. The host-only
   refusal hooks at the top serve navigation_relayout.c. */

#ifdef TILEFINCH_TEST_FAULTS
void navigation_test_refuse_next_static_fallback_layout(void)
{
    tilefinch_test_faults()->refuse_next_static_fallback_layout = true;
}

bool navigation_test_consume_static_fallback_layout_refusal(void)
{
    bool pending = tilefinch_test_faults()->refuse_next_static_fallback_layout;
    tilefinch_test_faults()->refuse_next_static_fallback_layout = false;
    return pending;
}

void navigation_test_refuse_next_same_document_relayout(void)
{
    tilefinch_test_faults()->refuse_next_same_document_relayout = true;
}

void navigation_test_refuse_next_relayout(void)
{
    tilefinch_test_faults()->refuse_next_same_document_relayout = true;
}

bool navigation_test_consume_same_document_relayout_refusal(void)
{
    bool pending = tilefinch_test_faults()->refuse_next_same_document_relayout;
    tilefinch_test_faults()->refuse_next_same_document_relayout = false;
    return pending;
}
#endif

/* Single-step movement may recycle a spilled position. Larger browser
   jumps only address the resident window. Script-local positions have
   their own identity-based lookup, including during parsing. */
static const char *history_destination(const NavigationSession *session,
                                       int delta, int *index, bool *local)
{
    if (!delta || delta < -63 || delta > 63 || !navigation_current(session))
        return NULL;
    *index = (int)session->history_index + delta;
    if (*index >= 0 && (size_t)*index < session->history_count) {
        const NavigationEntry *entry = &session->history[*index];
        if (local) *local = navigation_entry_is_same_document(session, entry);
        return entry->url;
    }
    const NavigationPosition *next = delta == 1 ? session->page.later
        : delta == -1 ? session->page.earlier : NULL;
    if (local) *local = next != NULL;
    return next ? next->url : NULL;
}

const char *navigation_history_destination(const NavigationSession *session,
                                           int delta, bool *same_document)
{
    int index;
    return history_destination(session, delta, &index, same_document);
}

const char *navigation_neighbor_url(const NavigationSession *session, bool forward)
{
    return navigation_history_destination(session, forward ? 1 : -1, NULL);
}

/* Move the full window by one slot. Recycle the incoming record on
   the opposite end, so traversal (and rollback) needs no allocation. */
static void history_shift(NavigationSession *session, bool forward)
{
    NavigationPage *page = &session->page;
    NavigationPosition **from = forward ? &page->later : &page->earlier;
    NavigationPosition **to = forward ? &page->earlier : &page->later;
    NavigationPosition *item = *from, saved = *item;
    *from = saved.next;
    NavigationEntry *first = session->history;
    size_t last = session->history_count - 1;
    navigation_history_pack(item, first + (forward ? 0 : last), *to);
    *to = item;
    memmove(first + !forward, first + forward, last * sizeof(*first));
    NavigationEntry *entry = first + (forward ? last : 0);
    memset(entry, 0, sizeof(*entry));
    entry->history_document_id = page->history_document_id;
    entry->url = saved.url;
    entry->title = saved.title;
    entry->effective_url = saved.effective_url;
    entry->script_state = saved.script_state;
    entry->script_history_position = saved.position;
    entry->view = saved.view;
}

const NavigationEntry *navigation_move_history(NavigationSession *session, int delta)
{
    int index;
    if (!history_destination(session, delta, &index, NULL)) return NULL;
    /* A shifted-out source has no retained entry. Never guess its URL. */
    session->traversal_source_plus_one = index >= 0 && (size_t)index < session->history_count
        && session->history_index < UINT8_MAX ? (uint8_t)(session->history_index + 1u) : 0;
    if (index < 0 || (size_t)index >= session->history_count)
        history_shift(session, delta > 0);
    else session->history_index = (size_t)index;
    return &session->history[session->history_index];
}

void navigation_restore_history_index(NavigationSession *session, size_t index)
{
    if (session && index < session->history_count) session->history_index = index;
}

static bool history_step(NavigationSession *session, bool forward,
                         const NavigationEntry **entry)
{
    const NavigationEntry *moved = navigation_move_history(session, forward ? 1 : -1);
    if (moved && entry) *entry = moved;
    return moved != NULL;
}

bool navigation_back(NavigationSession *session, const NavigationEntry **entry)
{
    return history_step(session, false, entry);
}

bool navigation_forward(NavigationSession *session,
                        const NavigationEntry **entry)
{
    return history_step(session, true, entry);
}

const NavigationEntry *navigation_current(const NavigationSession *session)
{
    if (session == NULL || session->history_count == 0
        || session->history_index >= session->history_count) return NULL;
    return &session->history[session->history_index];
}

/* Whether the committed layout paints anything a reader could see. */
static bool navigation_layout_paints_content(const LayoutDocument *layout)
{
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if ((command->type == DRAW_TEXT && command->text_length != 0)
            || (command->type == DRAW_IMAGE && command->width > 0
                && command->height > 0)) return true;
    }
    return false;
}

bool navigation_bot_wall(const NavigationSession *session,
                         NavigationBotWall *wall)
{
    if (wall != NULL) memset(wall, 0, sizeof(*wall));
    if (session == NULL || wall == NULL || !session->page.loaded) {
        return false;
    }
    long status = session->last_http_status;
    const NavigationEntry *entry = navigation_current(session);
    const char *vendor = session->last_bot_wall_vendor[0] != '\0'
        ? session->last_bot_wall_vendor
        : tilefinch_bot_wall_title_vendor(
              status, entry == NULL ? NULL : entry->title);
    bool refused_script = session->script_skipped_quota != 0
        || session->page.script_result.dynamic_scripts_quota_rejected != 0;
    if (vendor == NULL && (status < 400 || !refused_script)) return false;
    bool paints_nothing =
        !navigation_layout_paints_content(&session->page.layout);
    bool blank = vendor == NULL && paints_nothing;
    if (vendor == NULL && !blank) return false;
    wall->status = status;
    wall->blank_after_refused_script = blank;
    wall->paints_nothing = paints_nothing;
    if (vendor != NULL) {
        snprintf(wall->vendor, sizeof(wall->vendor), "%s", vendor);
    }
    const char *url = session->page.document_url[0] != '\0'
        ? session->page.document_url
        : (entry == NULL ? NULL : entry->url);
    (void) tilefinch_bot_wall_site(url, wall->site, sizeof(wall->site));
    return true;
}

bool navigation_urls_share_document(const char *left, const char *right)
{
    char current_url[NAVIGATION_URL_LIMIT];
    char target_url[NAVIGATION_URL_LIMIT];
    if (left == NULL || right == NULL
        || !tilefinch_url_normalize(
               left, current_url, sizeof(current_url))
        || !tilefinch_url_normalize(right, target_url, sizeof(target_url))) {
        return false;
    }
    char *current_fragment = strchr(current_url, '#');
    char *target_fragment = strchr(target_url, '#');
    if (current_fragment != NULL) *current_fragment = '\0';
    if (target_fragment != NULL) *target_fragment = '\0';
    return strcmp(current_url, target_url) == 0;
}

const char *navigation_document_url_for_entry(
    const NavigationSession *session, const NavigationEntry *entry)
{
    if (session == NULL) return NULL;
    if (!session->page.loaded || session->page.document_url[0] == '\0')
        return entry == NULL ? NULL : entry->url;
    if (navigation_entry_is_same_document(session, entry))
        return navigation_entry_effective_url(entry);
    return session->page.document_url;
}

const char *navigation_active_document_url(const NavigationSession *session)
{
    return navigation_document_url_for_entry(session, navigation_current(session));
}

bool navigation_entry_is_same_document(
    const NavigationSession *session, const NavigationEntry *entry)
{
    return session != NULL && session->page.loaded && entry != NULL
        && entry->history_document_id != 0
        && entry->history_document_id == session->page.history_document_id;
}

void navigation_claim_detached_view(NavigationSession *session, NavigationEntry *entry)
{
    if (session == NULL || entry == NULL || !entry->view_detached) return;
    budget_free(session->budget, entry->detached_view_url);
    entry->detached_view_url = NULL;
    entry->view_detached = false;
    entry->view = (PageViewState) {.scroll_y = entry->scroll_y};
    entry->detached_scroll_y = 0;
    if (entry->control_count) memset(entry->controls, 0, sizeof(entry->controls));
    entry->control_count = 0;
}

void navigation_note_reload(NavigationSession *session)
{
    if (session->history_count != 0)
        session->history[session->history_index].scroll_manual =
            script_runtime_scroll_manual(session->page.runtime);
}

/* Confirm the complete target before moving: a refused traversal must
   not publish even an intermediate URL or scroll position. */
static bool history_seek(NavigationSession *session, uint32_t position,
                         const char *url, int scroll_y)
{
    NavigationEntry *source = &session->history[session->history_index];
    for (size_t i = 0; i < session->history_count; i++) {
        NavigationEntry *entry = &session->history[i];
        if (navigation_entry_is_same_document(session, entry)
            && entry->script_history_position == position
            && !strcmp(navigation_entry_effective_url(entry), url)) {
            source->scroll_y = scroll_y;
            session->history_index = i;
            return true;
        }
    }
    bool forward = position > source->script_history_position;
    NavigationPosition *p = forward ? session->page.later : session->page.earlier;
    for (unsigned steps = 1; p && steps <= 64; p = p->next, steps++) {
        if (p->position != position || strcmp(p->effective_url ? p->effective_url : p->url, url))
            continue;
        source->scroll_y = scroll_y;
        session->history_index = forward ? session->history_count - 1 : 0;
        while (steps--) history_shift(session, forward);
        return true;
    }
    return false;
}

/* Invoked only by the current top-level realm after publication. Never
   recursively execute page code while changing the native cursor. */
static bool navigation_script_history(void *opaque, ScriptHistoryAction action,
                                      uint32_t position, const char *url, int *scroll_y)
{
    NavigationSession *session = opaque;
    if (!navigation_entry_is_same_document(session, navigation_current(session))
        || strlen(url) >= NAVIGATION_URL_LIMIT) return false;
    NavigationEntry *current = &session->history[session->history_index];
    char base[NAVIGATION_URL_LIMIT];
    if (!navigation_document_resource_base(&session->page.document, url, base))
        return false;
    if (action == SCRIPT_HISTORY_PUSH) {
        current->scroll_y = *scroll_y;
        if (!navigation_history_push_live(session, url)) return false;
        current = &session->history[session->history_index];
        current->scroll_y = *scroll_y;
    } else if (action == SCRIPT_HISTORY_MOVE) {
        if (!history_seek(session, position, url, *scroll_y)) return false;
        current = &session->history[session->history_index];
        *scroll_y = current->scroll_y;
    } else if (strcmp(navigation_entry_effective_url(current), url)) {
        if (current->view_detached) return false;
        char *copy = navigation_bounded_copy(session->budget, url, NAVIGATION_URL_LIMIT);
        if (!copy) return false;
        budget_free(session->budget, current->url);
        budget_free(session->budget, current->effective_url);
        current->url = copy;
        current->effective_url = NULL;
    }
    current->script_history_position = position;
    if (strcmp(session->page.document_url, url)) session->page.url_revision++;
    snprintf(session->page.document_url, sizeof(session->page.document_url), "%s", url);
    snprintf(session->page.resource_base_url, sizeof(session->page.resource_base_url),
             "%s", base);
    return true;
}

/* A revisited page can inspect its own neighbours before publication.
   Never consult the outgoing page's overflow lists or expose another
   document's address. The live cursor uses the same ownership test. */
unsigned navigation_restored_target(void *opaque, int delta, ScriptHistoryTarget *target)
{
    const NavigationSession *session = opaque;
    const NavigationEntry *owner = navigation_current(session);
    /* During parsing a staged push discards everything after this entry. */
    if (!target) return owner ? (unsigned) session->history_index + 1 : 0;
    int index = (int)session->history_index + delta;
    if (!owner || !owner->history_document_id ||
        index < 0 || index >= (int)session->history_count) return 0;
    const NavigationEntry *entry = &session->history[index];
    if (entry->history_document_id != owner->history_document_id)
        return SCRIPT_HISTORY_OTHER_DOCUMENT;
    target->position = entry->script_history_position;
    target->url = navigation_entry_effective_url(entry);
    target->state = entry->script_state;
    return 1;
}

static unsigned history_lookup(void *opaque, int delta, ScriptHistoryTarget *target)
{
    const NavigationSession *session = opaque;
    if (!navigation_entry_is_same_document(session, navigation_current(session))) return 0;
    if (!target) {
        unsigned count = (unsigned) session->history_count;
        for (NavigationPosition *p = session->page.earlier; p; p = p->next) count++;
        for (NavigationPosition *p = session->page.later; p; p = p->next) count++;
        return count;
    }
    int index = (int)session->history_index + delta;
    int count = (int)session->history_count;
    if (index >= 0 && index < count)
        return navigation_restored_target(opaque, delta, target);
    NavigationPosition *p = index < 0 ? session->page.earlier : session->page.later;
    int skip = index < 0 ? -index - 1 : index - count;
    while (p && skip-- > 0) p = p->next;
    if (!p) return 0;
    target->position = p->position;
    target->state = p->script_state;
    target->url = p->effective_url ? p->effective_url : p->url;
    return 1;
}

const char *navigation_traversal_url(const NavigationSession *session, int delta)
{
    bool local = false;
    const char *url = navigation_history_destination(session, delta, &local);
    return local ? NULL : url;
}

void navigation_keep_history_states(NavigationSession *session)
{
    if (session->page.runtime == NULL) return;
    for (size_t i = 0; i < session->history_count; i++) {
        NavigationEntry *entry = &session->history[i];
        char *state = NULL;
        if (!navigation_entry_is_same_document(session, entry)
            || !script_runtime_history_state(session->page.runtime,
                   entry->script_history_position, &state)) continue;
        budget_free(session->budget, entry->script_state);
        entry->script_state = state;
    }
}

void navigation_attach_history(NavigationSession *session)
{
    script_runtime_bind_history(session->page.runtime, navigation_script_history,
                                history_lookup, session);
}

void navigation_bind_history_document(NavigationSession *session)
{
    if (session == NULL || !session->page.loaded || session->history_count == 0
        || session->history_index >= session->history_count) return;
    NavigationPage *page = &session->page;
    NavigationEntry *entry = &session->history[session->history_index];
    const char *previous = navigation_entry_effective_url(entry);
    if (entry->history_document_id != 0 && strcmp(previous, page->document_url) == 0) {
        /* Recreating this entry at the same effective URL restores its
           lineage. Its real fragment siblings need not fetch again. */
        page->history_document_id = entry->history_document_id;
        navigation_attach_history(session);
        if (entry->view_detached && navigation_urls_share_document(
                navigation_entry_view_url(entry), page->document_url)) {
            budget_free(session->budget, entry->detached_view_url);
            entry->detached_view_url = NULL;
            entry->view_detached = false;
        }
        return;
    }
    /* As in navigation_seed_history, only the exact prior owner can
       inherit script state. Do this even if copying the redirect fails:
       a later reload must not relabel the old snapshot as the new page's. */
    budget_free(session->budget, entry->script_state);
    entry->script_state = NULL;
    entry->script_history_position = 0;
    bool alias = strcmp(entry->url, page->document_url) != 0;
    char *effective = alias
        ? navigation_bounded_copy(session->budget, page->document_url, NAVIGATION_URL_LIMIT) : NULL;
    bool admitted = !alias || effective != NULL;
    bool same_owner = navigation_urls_share_document(
        navigation_entry_view_url(entry), page->document_url);
    if (admitted && same_owner && entry->view_detached) {
        /* This really is the saved owner again. The restore already applied
           its scroll (including any new geometry clamp). */
        budget_free(session->budget, entry->detached_view_url);
        entry->detached_view_url = NULL;
        entry->view_detached = false;
    } else if (!admitted || !same_owner) {
        if (!entry->view_detached && (entry->basic_view || entry->control_count != 0
                || entry->scroll_y != 0 || entry->focus_kind != 0)) {
            entry->view_detached = true;
            entry->detached_scroll_y = entry->scroll_y;
            entry->detached_view_url = entry->effective_url;
            entry->effective_url = NULL;
        }
        if (!same_owner && !navigation_urls_share_document(previous, page->document_url))
            (void) navigation_set_scroll(session, 0);
    }
    budget_free(session->budget, entry->effective_url);
    entry->effective_url = effective;
    /* On refusal the saved owner remains detached, not relabeled with the
       request address. The committed page still knows where it landed. */
    entry->history_document_id = admitted ? page->history_document_id : 0;
    if (admitted) navigation_attach_history(session);
}

static bool navigation_urls_are_fragment_traversal(const char *left, const char *right)
{
    char current_url[NAVIGATION_URL_LIMIT];
    char target_url[NAVIGATION_URL_LIMIT];
    return left != NULL && right != NULL
        && tilefinch_url_normalize(left, current_url, sizeof(current_url))
        && tilefinch_url_normalize(right, target_url, sizeof(target_url))
        && (strcmp(current_url, target_url) != 0
            || strchr(target_url, '#') != NULL)
        && navigation_urls_share_document(current_url, target_url);
}

bool navigation_url_is_same_document(
    const NavigationSession *session, const char *url)
{
    const char *current_url = navigation_active_document_url(session);
    return current_url != NULL && url != NULL && strchr(url, '#') != NULL
        && navigation_urls_are_fragment_traversal(current_url, url);
}

void navigation_clear_history(NavigationSession *session)
{
    navigation_positions_clear(session->budget, &session->page.earlier);
    navigation_positions_clear(session->budget, &session->page.later);
    for (size_t index = 0; index < session->history_count; index++)
        navigation_entry_destroy(session->budget, &session->history[index]);
    session->history_count = session->history_index = 0;
}

static bool history_record_url_valid(const char *url)
{
    return url != NULL && url[0] != '\0'
        && strnlen(url, NAVIGATION_URL_LIMIT) < NAVIGATION_URL_LIMIT;
}

bool navigation_replace_history(
    NavigationSession *session, const NavigationHistoryRecord *records,
    size_t count, size_t current_index)
{
    if (session == NULL || records == NULL || count == 0
        || count > session->history_capacity || current_index >= count) {
        return false;
    }
    NavigationEntry staged[64] = {{0}};
    for (size_t index = 0; index < count; index++) {
        const NavigationHistoryRecord *source = &records[index];
        if (!history_record_url_valid(source->url)
            || (source->effective_url != NULL && !history_record_url_valid(source->effective_url))
            || (source->view_detached && source->detached_view_url != NULL
                && !history_record_url_valid(source->detached_view_url))
            || source->title == NULL
            || source->control_count > NAVIGATION_HISTORY_CONTROL_LIMIT
            || (source->control_count != 0 && source->controls == NULL)
            || strnlen(source->title, NAVIGATION_TITLE_LIMIT)
                   >= NAVIGATION_TITLE_LIMIT) {
            for (size_t retained = 0; retained < index; retained++)
                navigation_entry_destroy(session->budget, &staged[retained]);
            return false;
        }
        staged[index].url = navigation_bounded_copy(
            session->budget, source->url, NAVIGATION_URL_LIMIT);
        staged[index].title = navigation_bounded_copy(
            session->budget, source->title, NAVIGATION_TITLE_LIMIT);
        if (source->effective_url != NULL)
            staged[index].effective_url = navigation_bounded_copy(
                session->budget, source->effective_url, NAVIGATION_URL_LIMIT);
        if (source->view_detached && source->detached_view_url != NULL)
            staged[index].detached_view_url = navigation_bounded_copy(
                session->budget, source->detached_view_url, NAVIGATION_URL_LIMIT);
        if (staged[index].url == NULL || staged[index].title == NULL
            || (source->effective_url != NULL && staged[index].effective_url == NULL)
            || (source->view_detached && source->detached_view_url != NULL
                && staged[index].detached_view_url == NULL)) {
            for (size_t retained = 0; retained <= index; retained++)
                navigation_entry_destroy(session->budget, &staged[retained]);
            return false;
        }
        staged[index].view = source->view;
        if (staged[index].scroll_y < 0) staged[index].scroll_y = 0;
        staged[index].view_detached = source->view_detached;
        staged[index].detached_scroll_y =
            source->detached_scroll_y < 0 ? 0 : source->detached_scroll_y;
        staged[index].control_count = source->control_count;
        if (source->control_count != 0)
            memcpy(staged[index].controls, source->controls,
                   source->control_count * sizeof(*source->controls));
    }
    if (session->page.loaded
        && strcmp(navigation_entry_effective_url(&staged[current_index]),
                  session->page.document_url) == 0)
        staged[current_index].history_document_id = session->page.history_document_id;
    navigation_clear_history(session);
    memcpy(session->history, staged, count * sizeof(*staged));
    session->history_count = count;
    session->history_index = current_index;
    return true;
}

bool navigation_commit_same_document_url(NavigationSession *session,
                                         const char *url)
{
    const NavigationEntry *current = navigation_current(session);
    if (session == NULL || url == NULL || url[0] == '\0' || current == NULL
        || strlen(url) >= NAVIGATION_URL_LIMIT
        || !navigation_url_is_same_document(session, url)) return false;
    char old_url[NAVIGATION_URL_LIMIT];
    const char *active_url = navigation_active_document_url(session);
    if (active_url == NULL) return false;
    snprintf(old_url, sizeof(old_url), "%s", active_url);
    char observed_old_base[NAVIGATION_URL_LIMIT];
    if (!navigation_document_resource_base(
            &session->page.document, old_url, observed_old_base)) {
        return false;
    }
    char next_base[NAVIGATION_URL_LIMIT];
    if (!navigation_document_resource_base(
            &session->page.document, url, next_base)) return false;
    /* Allocate and publish native history first. A broken page realm cannot
       turn a fragment link into a network request or dead control; URL
       reflection/hashchange is advisory after the native commit. */
    char committed[NAVIGATION_URL_LIMIT];
    if (!tilefinch_url_normalize(old_url, committed, sizeof(committed)))
        return false;
    char requested[NAVIGATION_URL_LIMIT];
    if (!tilefinch_url_normalize(url, requested, sizeof(requested)))
        return false;
    if (strcmp(committed, requested) == 0) {
        /* The same fragment again: its entry stays the current one. */
        url = old_url;
    } else {
        uint32_t position = current->script_history_position + 1;
        if (!navigation_history_push_live(session, url)) return false;
        session->history[session->history_index].script_history_position =
            position;
    }
    session->page.url_revision++;
    /* Another URL of this document: forget the kept declarations. */
    media_declared_video_cache_destroy(&session->page.document);
    navigation_mark_fragment_target(session, url);
    if (session->page.runtime != NULL) {
        (void) script_runtime_commit_same_document(
            session->page.runtime, url, old_url,
            &session->page.script_result);
    }
    /* hashchange is allowed to mutate the first connected <base>.  Publish
       the resource base from the post-callback DOM, not the pre-dispatch
       snapshot, so later relative links/forms agree with document.baseURI.
       Native history is already committed here; a rare bounded
       recalculation refusal therefore keeps the last valid preflight value
       rather than reporting a transactional failure after publication. */
    char post_callback_base[NAVIGATION_URL_LIMIT];
    if (navigation_document_resource_base(
            &session->page.document, navigation_active_document_url(session), post_callback_base)) {
        snprintf(next_base, sizeof(next_base), "%s", post_callback_base);
    }
    snprintf(session->page.resource_base_url,
             sizeof(session->page.resource_base_url), "%s", next_base);
    return true;
}

bool navigation_restore_same_document_url(NavigationSession *session,
                                          const char *url,
                                          const char *old_url,
                                          bool *restore_view)
{
    if (!restore_view) return false;
    *restore_view = true;
    const NavigationEntry *current = navigation_current(session);
    if (!navigation_entry_is_same_document(session, current)
        || url == NULL || old_url == NULL
        || strcmp(navigation_document_url_for_entry(session, current), url) != 0) {
        return false;
    }
    char observed_old_base[NAVIGATION_URL_LIMIT];
    if (!navigation_document_resource_base(
            &session->page.document, old_url, observed_old_base)) {
        return false;
    }
    char next_base[NAVIGATION_URL_LIMIT];
    if (!navigation_document_resource_base(
            &session->page.document, url, next_base)) return false;
    session->page.url_revision++;
    media_declared_video_cache_destroy(&session->page.document);
    snprintf(session->page.document_url, sizeof(session->page.document_url), "%s", url);
    navigation_mark_fragment_target(session, url);
    if (session->page.runtime != NULL) {
        /* The history callback can itself navigate. */
        (void) script_runtime_restore_same_document(
            session->page.runtime, current->script_history_position, url, old_url,
            restore_view, &session->page.script_result);
    }
    /* popstate/hashchange can likewise replace or edit <base>. */
    char post_callback_base[NAVIGATION_URL_LIMIT];
    if (navigation_document_resource_base(
            &session->page.document, navigation_active_document_url(session), post_callback_base)) {
        snprintf(next_base, sizeof(next_base), "%s", post_callback_base);
    }
    snprintf(session->page.resource_base_url,
             sizeof(session->page.resource_base_url), "%s", next_base);
    return true;
}

/* Publish the last request against the layout the reader will see, not the
   superseded box tree from before the callback. */
static bool navigation_publish_script_scroll(NavigationSession *session)
{
    int requested = 0;
    if (!script_runtime_consume_scroll(session->page.runtime, &requested))
        return true;
    int maximum = navigation_max_scroll(session);
    return navigation_set_scroll(session, requested < maximum ? requested : maximum);
}

bool navigation_settle_same_document_events(NavigationSession *session)
{
    if (session == NULL || !session->page.loaded) return false;
    ScriptRuntime *runtime = session->page.runtime;
    if (runtime == NULL) return true;

    /* The event callbacks themselves are synchronous, but DOM mutations are
       journaled for a bounded transactional relayout.  Settle that journal
       before BrowserEngine resolves fragment or restored-history geometry.
       A page scroll requested by the callback is applied against the new
       layout, then the user agent's fragment/history scroll may override it. */
    return (!script_runtime_consume_relayout(runtime) || navigation_relayout(session))
        && navigation_publish_script_scroll(session);
}

static bool navigation_fragment_decode(const TilefinchUrl *parsed,
                                       char *output, size_t capacity,
                                       size_t *length)
{
    if (length != NULL) *length = 0;
    if (parsed == NULL || output == NULL || capacity == 0
        || parsed->fragment_length >= capacity) return false;
    size_t used = 0;
    const char *source = parsed->value + parsed->fragment_offset;
    for (size_t at = 0; at < parsed->fragment_length; at++) {
        unsigned char value = (unsigned char) source[at];
        if (value == '%' && at + 2u < parsed->fragment_length
            && isxdigit((unsigned char) source[at + 1u])
            && isxdigit((unsigned char) source[at + 2u])) {
            unsigned char high = (unsigned char) source[++at];
            unsigned char low = (unsigned char) source[++at];
            high = (unsigned char) (isdigit(high) ? high - '0'
                                      : tolower(high) - 'a' + 10);
            low = (unsigned char) (isdigit(low) ? low - '0'
                                     : tolower(low) - 'a' + 10);
            value = (unsigned char) ((high << 4) | low);
        }
        if (value == 0 || used + 1u >= capacity) return false;
        output[used++] = (char) value;
    }
    output[used] = '\0';
    if (length != NULL) *length = used;
    return true;
}

/* Whether something around TARGET is closed: a <details> without `open`
   that does not show it, or hidden=until-found. OPEN opens it all. */
static bool navigation_target_closed(lxb_dom_node_t *target, bool open)
{
    bool closed = false;
    for (lxb_dom_node_t *at = target; at != NULL && at->parent != NULL
         && (open || !closed); at = at->parent) {
        size_t length = 0;
        const char *hidden = document_attribute(at, "hidden", &length);
        if (hidden != NULL && length == 11
            && strncasecmp(hidden, "until-found", 11) == 0) {
            closed = true;
            if (open)
                (void) lxb_dom_element_remove_attribute(
                    lxb_dom_interface_element(at),
                    (const lxb_char_t *) "hidden", 6);
        }
        if (document_node_is_tag(at->parent, LXB_TAG_DETAILS)
            && !lxb_dom_element_has_attribute(
                   lxb_dom_interface_element(at->parent),
                   (const lxb_char_t *) "open", 4)
            && document_details_summary(at->parent) != at) {
            closed = true;
            if (open)
                (void) lxb_dom_element_set_attribute(
                    lxb_dom_interface_element(at->parent),
                    (const lxb_char_t *) "open", 4,
                    (const lxb_char_t *) "", 0);
        }
    }
    return closed;
}

/* Moves the :target marker to the element the fragment of `url` names: the
   first with that id, else the first such <a name>. The page is laid out
   again only when a rule asks, or when the element was in closed content.
   A page with scripts opens that itself; true says that it has to. */
bool navigation_mark_fragment_target(NavigationSession *session,
                                     const char *url)
{
    TilefinchUrl parsed;
    char identifier[NAVIGATION_URL_LIMIT];
    size_t length = 0;
    if (session == NULL || url == NULL || !session->page.loaded
        || session->page.document.html == NULL
        || !tilefinch_url_parse(url, &parsed)) return false;
    if (parsed.has_fragment
        && !navigation_fragment_decode(&parsed, identifier,
                                       sizeof(identifier), &length))
        return false;
    lxb_dom_node_t *root = lxb_dom_interface_node(session->page.document.html);
    lxb_dom_node_t *marked = NULL, *target = NULL, *named = NULL;
    lxb_dom_node_t *node = root;
    for (size_t visited = 0; node != NULL
         && visited < NAVIGATION_DOM_TRAVERSAL_NODE_LIMIT; visited++) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            size_t size = 0;
            const char *value;
            if (marked == NULL && document_attribute(
                    node, NAVIGATION_TARGET_MARKER, NULL) != NULL)
                marked = node;
            if (length != 0 && target == NULL
                && (value = document_attribute(node, "id", &size)) != NULL
                && size == length && memcmp(value, identifier, length) == 0)
                target = node;
            else if (length != 0 && named == NULL
                     && node->local_name == LXB_TAG_A
                     && (value = document_attribute(node, "name", &size))
                            != NULL
                     && size == length
                     && memcmp(value, identifier, length) == 0) named = node;
        }
        if (node->first_child != NULL
            && !document_node_is_shadow_carrier(node)) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        node = node == root ? NULL : node->next;
    }
    if (target == NULL) target = named;
    bool scripted = session->page.runtime != NULL;
    bool closed = navigation_target_closed(target, !scripted);
    if (target == marked && (scripted || !closed)) return closed;
    static const lxb_char_t name[] = NAVIGATION_TARGET_MARKER;
    if (marked != NULL)
        (void) lxb_dom_element_remove_attribute(
            lxb_dom_interface_element(marked), name, sizeof(name) - 1u);
    if (target != NULL)
        (void) lxb_dom_element_set_attribute(
            lxb_dom_interface_element(target), name, sizeof(name) - 1u,
            (const lxb_char_t *) "", 0);
    document_style_changed();
    if ((scripted || !closed)
        && !stylesheet_selectors_contain(&session->page.stylesheet, ":target"))
        return closed;
    layout_reuse_cache_reset(session->page.layout_reuse);
    (void) navigation_relayout(session);
    return closed && scripted;
}

static lxb_dom_node_t *navigation_fragment_target(
    NavigationSession *session, const char *identifier, size_t length)
{
    if (session == NULL || identifier == NULL || length == 0
        || session->page.document.html == NULL) return NULL;
    lxb_dom_node_t *root = lxb_dom_interface_node(
        session->page.document.html);
    lxb_dom_node_t *body = document_body_node(&session->page.document);
    size_t reader_kind_length = 0;
    const char *reader_kind = body == NULL ? NULL
        : document_attribute(
              body, "data-tilefinch-reader-kind", &reader_kind_length);
    /* Never discover this root from an author-controlled attribute. The
       BrowserEngine retains the exact native clone through a generation-safe
       handle; an authored direct-child lookalike must not win fragment
       routing while the actual extracted tree is active. */
    lxb_dom_node_t *extracted_root = NULL;
    if (reader_kind != NULL && reader_kind_length != 0u
        && session->page.reader_root_kind != READER_PAGE_RAW) {
        const char *expected = reader_page_kind_name(
            session->page.reader_root_kind);
        size_t expected_length = strlen(expected);
        if (expected_length == reader_kind_length
            && memcmp(expected, reader_kind, expected_length) == 0) {
            if (session->page.runtime != NULL) {
                extracted_root = session->page.reader_root_handle == 0
                    ? NULL : script_runtime_node_handle_resolve_connected(
                          session->page.runtime,
                          session->page.reader_root_handle);
            } else if (session->page.reader_root_handle == 0) {
                extracted_root = session->page.reader_root;
            }
            if (extracted_root != NULL
                && extracted_root->parent != body) extracted_root = NULL;
        }
    }
    char extracted_identifier[NAVIGATION_URL_LIMIT];
    static const char prefix[] = READER_EXTRACTED_ANCHOR_PREFIX;
    size_t prefix_length = sizeof(prefix) - 1u;
    bool try_extracted = extracted_root != NULL
        && length < sizeof(extracted_identifier) - prefix_length;
    bool basic_main = try_extracted
        && session->page.reader_root_kind == READER_PAGE_BASIC
        && length == sizeof(READER_BASIC_MAIN_FRAGMENT) - 1u
        && memcmp(identifier, READER_BASIC_MAIN_FRAGMENT, length) == 0;
    if (try_extracted) {
        memcpy(extracted_identifier, prefix, prefix_length);
        memcpy(extracted_identifier + prefix_length, identifier, length);
        extracted_identifier[prefix_length + length] = '\0';
    }
    /* Prefer either extracted anchor form before the hidden raw source tree.
       Basic/Reader keeps authored href fragments stable and prefixes only
       clone targets, including legacy <a name> anchors. */
    unsigned pass_count = (try_extracted ? 4u : 2u) + (basic_main ? 1u : 0u);
    for (unsigned pass = 0; pass < pass_count; pass++) {
        bool native_main = basic_main && pass == 0;
        unsigned normal_pass = pass - (basic_main && !native_main ? 1u : 0u);
        bool extracted_pass = try_extracted && normal_pass < 2u;
        bool legacy_name = try_extracted ? (normal_pass == 1u || normal_pass == 3u)
                                         : normal_pass == 1u;
        const char *wanted = extracted_pass
            ? extracted_identifier : identifier;
        size_t wanted_length = extracted_pass
            ? prefix_length + length : length;
        size_t visited = 0;
        lxb_dom_node_t *scan_root = extracted_pass
            ? extracted_root : root;
        lxb_dom_node_t *node = scan_root;
        while (node != NULL && visited++ < NAVIGATION_DOM_TRAVERSAL_NODE_LIMIT) {
            size_t candidate_length = 0;
            const char *candidate = legacy_name && node->type
                        == LXB_DOM_NODE_TYPE_ELEMENT
                    && node->local_name == LXB_TAG_A
                ? document_attribute(node, "name", &candidate_length)
                : (!legacy_name
                    ? document_attribute(node, "id", &candidate_length)
                    : NULL);
            bool matched = candidate != NULL
                && candidate_length == wanted_length
                && memcmp(candidate, wanted, wanted_length) == 0;
            if (native_main)
                matched = document_attribute(node, READER_BASIC_MAIN_MARKER, NULL) != NULL;
            /* Extracted passes are restricted to the exact native root that
               matches the body's active presentation marker. This provenance
               makes its neutral markers and empty legacy anchors safe
               zero-size targets while preventing a hidden raw-tree duplicate
               (or an authored look-alike elsewhere) from winning. A
               provisional layout has no box yet for a node below its cut,
               so its first candidate is the one to lay out through
               (navigation_scroll_to_fragment). */
            if (matched && (session->page.layout_provisional
                            || layout_box_for_node(&session->page.layout,
                                                   node) != NULL))
                return node;
            if (node->first_child != NULL) {
                node = node->first_child;
                continue;
            }
            while (node != NULL && node != scan_root && node->next == NULL)
                node = node->parent;
            node = node == NULL || node == scan_root ? NULL : node->next;
        }
    }
    return NULL;
}

bool navigation_scroll_to_fragment(
    NavigationSession *session, const char *url)
{
    TilefinchUrl parsed;
    if (session == NULL || url == NULL
        || !tilefinch_url_parse(url, &parsed)) return false;
    if (!parsed.has_fragment || parsed.fragment_length == 0)
        return navigation_set_scroll(session, 0);
    char identifier[NAVIGATION_URL_LIMIT];
    size_t length = 0;
    if (!navigation_fragment_decode(
            &parsed, identifier, sizeof(identifier), &length)) return true;
    lxb_dom_node_t *target = navigation_fragment_target(
        session, identifier, length);
    if (target == NULL && length == 3u
        && strncasecmp(identifier, "top", 3u) == 0)
        return navigation_set_scroll(session, 0);
    /* The target may lie below a provisional layout's placeholder: the
       page is laid out only through it and the screens below, where the
       complete layout would place them (the rest follows in idle work),
       or completed when that cannot be proven. The lookup then runs on the
       new layout: a complete one may pick a later candidate. */
    if (target != NULL && session->page.layout_provisional) {
        (void) navigation_complete_layout_through(session, target);
        target = navigation_fragment_target(session, identifier, length);
    }
    const LayoutNodeBox *box = target == NULL ? NULL
        : layout_box_for_node(&session->page.layout, target);
    if (box == NULL) return true;
    int maximum = viewport_max_scroll_css(
        &session->viewport, session->page.layout.height);
    int scroll = box->y < 0 ? 0 : (box->y < maximum ? box->y : maximum);
    bool scrolled = navigation_set_scroll(session, scroll);
    navigation_note_layout_jump(session, target);
    return scrolled;
}

void navigation_discard_current_page(NavigationSession *session)
{
    if (session != NULL) navigation_page_destroy(session);
}

bool navigation_set_scroll(NavigationSession *session, int scroll_y)
{
    NavigationEntry *entry = session != NULL && session->history_count != 0
                             ? &session->history[session->history_index] : NULL;
    int next = scroll_y < 0 ? 0 : scroll_y;
    if (session != NULL && session->page.runtime != NULL) {
        /* Native scrolling is a user-agent operation; a page exception only
           prevents the advisory JS reflection, never the viewport movement. */
        if (session->committed_layout_servable) {
            /* Scroll feedback during a replacement build must not reenter
               author code: even the advisory viewport setter is observable. */
            session->committed_scroll_reflection_pending = true;
        } else {
            (void) script_runtime_set_page_scroll(session->page.runtime, next);
        }
    }
    if (entry != NULL && entry->scroll_y != next
        && session->page.deferred_image_targets != NULL) {
        session->page.image_continuation_pending = true;
        session->page.deferred_image_rank_valid = false;
    }
    if (entry != NULL) {
        entry->scroll_y = next;
        int64_t moved = (int64_t) next - session->page.viewport_images_scroll_y;
        if (moved < 0) moved = -moved;
        if (moved >= session->viewport.css_height / 2) {
            session->page.viewport_images_pending = true;
            session->page.viewport_images_moved = true;
            session->page.image_reveal_look = session->page.image_reveal_armed;
        }
    }
    return entry != NULL;
}

void navigation_clamp_scroll_to_layout(NavigationSession *session)
{
    navigation_shift_scroll_to_layout(session, 0);
}

void navigation_shift_scroll_to_layout(NavigationSession *session, int shift)
{
    NavigationEntry *entry = session != NULL && session->history_count != 0
        ? &session->history[session->history_index] : NULL;
    if (entry == NULL) return;
    int maximum = viewport_max_scroll_css(
        &session->viewport, session->page.layout.height);
    int64_t scroll = (int64_t) entry->scroll_y + shift;
    if (scroll < 0) scroll = 0;
    if (scroll > maximum) scroll = maximum;
    if (scroll == entry->scroll_y) return;
    /* A relayout may shrink the document under an existing scroll position,
       or move what the reader looks at.
       Update native geometry now, but never invoke an author viewport setter
       from the publication tail: it could delete the newly laid-out text. */
    if (session->page.runtime != NULL) {
        session->committed_scroll_reflection_pending = true;
    }
    entry->scroll_y = (int) scroll;
}

#include "navigation/runtime_advance.inc"
