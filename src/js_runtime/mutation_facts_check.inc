/* Host-only validation, compiled out of the PSP and trace-free builds
   (included by js_runtime_dispatch.c under !TILEFINCH_NO_TRACE && !__PSP__).

   TILEFINCH_TRACE_MUTATION_FACTS=1: hold the facts the bridge sets on each
   mutation record (ScriptMutationRecord.effects, the journal's OR) against
   the table that defines them, wherever a journal is consumed or a reader
   walks one:

     - a record's bits are exactly what its kind, its attribute name and
       inserted_from_detached give (script_mutation_record_effects);
     - the journal's bits hold every record's, and nothing else unless the
       journal overflowed (a write without a record still counts);
     - a reader that acted on a record as some fact finds that fact on the
       record and on the journal;
     - where a reader asks whether every record is one of a set of facts,
       walking the records and testing the journal's bits agree;
     - where a reader skips a journal for lacking a fact
       (script_mutations_any), no record has it.

   Prints `mutation-facts journals= records= acted= skipped= violations=`
   at exit,
   and up to eight `mutation-facts-violation` lines. The value `abort`
   aborts at the first violation instead, so a test run under it fails. */

static struct {
    int state; /* -1 unsampled, 0 off, 1 count, 2 abort */
    unsigned long journals;
    unsigned long records;
    unsigned long acted;
    unsigned long skipped;
    unsigned long violations;
} mutation_facts = {.state = -1};

static void mutation_facts_report(void)
{
    fprintf(stderr, "mutation-facts journals=%lu records=%lu acted=%lu "
            "skipped=%lu violations=%lu\n", mutation_facts.journals,
            mutation_facts.records, mutation_facts.acted,
            mutation_facts.skipped, mutation_facts.violations);
}

bool script_mutation_facts_checking(void)
{
    if (mutation_facts.state < 0) {
        const char *value = getenv("TILEFINCH_TRACE_MUTATION_FACTS");
        mutation_facts.state = value == NULL ? 0
            : strcmp(value, "abort") == 0 ? 2 : 1;
        if (mutation_facts.state != 0) atexit(mutation_facts_report);
    }
    return mutation_facts.state != 0;
}

static void mutation_facts_violation(const char *site, const char *what,
                                     const ScriptMutationJournal *journal,
                                     const ScriptMutationRecord *record,
                                     unsigned wanted)
{
    mutation_facts.violations++;
    if (mutation_facts.violations <= 8 || mutation_facts.state == 2)
        fprintf(stderr, "mutation-facts-violation site=%s what=%s kind=%d "
                "attribute=\"%s\" record=0x%x journal=0x%x wanted=0x%x\n",
                site, what, record == NULL ? -1 : (int) record->kind,
                record == NULL ? "" : record->attribute,
                record == NULL ? 0u : (unsigned) record->effects,
                journal == NULL ? 0u : (unsigned) journal->effects, wanted);
    if (mutation_facts.state == 2) abort();
}

void script_mutation_facts_check(const ScriptMutationJournal *journal,
                                 const char *site)
{
    if (journal == NULL) return;
    mutation_facts.journals++;
    unsigned all = 0;
    size_t count = journal->count <= SCRIPT_MUTATION_JOURNAL_LIMIT
        ? journal->count : SCRIPT_MUTATION_JOURNAL_LIMIT;
    for (size_t i = 0; i < count; i++) {
        const ScriptMutationRecord *record = &journal->records[i];
        unsigned wanted = script_mutation_record_effects(record);
        mutation_facts.records++;
        if (record->effects != wanted)
            mutation_facts_violation(site, "record", journal, record, wanted);
        all |= wanted;
    }
    /* What makes "not overflowed" and COMPLETE the same journals, and the
       doubts each other's: held for the bridge's own journals (tests set
       single flags by hand). */
    if (strcmp(site, "consume") == 0
        && ((journal->retirement_unobserved && !journal->overflowed)
            || (journal->overflowed && !journal->conservative_resource_scan)
            || (journal->stylesheet_rebuild_required
                && !journal->resource_rebuild_required)
            || (journal->image_rebuild_required
                && !journal->resource_rebuild_required)))
        mutation_facts_violation(site, "flags", journal, NULL, 0);
    if ((journal->effects & all) != all)
        mutation_facts_violation(site, "journal-lacks", journal, NULL, all);
    else if (!journal->overflowed && journal->effects != all)
        mutation_facts_violation(site, "journal-extra", journal, NULL, all);
}

void script_mutation_facts_acted(const ScriptMutationJournal *journal,
                                 const ScriptMutationRecord *record,
                                 unsigned effects, const char *site)
{
    mutation_facts.acted++;
    if (record != NULL && (record->effects & effects) == 0)
        mutation_facts_violation(site, "acted-record", journal, record,
                                 effects);
    else if (journal != NULL && (journal->effects & effects) == 0)
        mutation_facts_violation(site, "acted-journal", journal, record,
                                 effects);
}

void script_mutation_facts_skipped(const ScriptMutationJournal *journal,
                                   unsigned effects)
{
    if (journal == NULL) return;
    mutation_facts.skipped++;
    size_t count = journal->count <= SCRIPT_MUTATION_JOURNAL_LIMIT
        ? journal->count : SCRIPT_MUTATION_JOURNAL_LIMIT;
    for (size_t i = 0; i < count; i++) {
        const ScriptMutationRecord *record = &journal->records[i];
        if ((script_mutation_record_effects(record) & effects) != 0) {
            mutation_facts_violation("skip", "skipped-record", journal,
                                     record, effects);
            return;
        }
    }
}

void script_mutation_facts_within(const ScriptMutationJournal *journal,
                                  unsigned allowed, const char *site)
{
    if (journal == NULL) return;
    mutation_facts.acted++;
    bool records = true;
    size_t count = journal->count <= SCRIPT_MUTATION_JOURNAL_LIMIT
        ? journal->count : SCRIPT_MUTATION_JOURNAL_LIMIT;
    for (size_t i = 0; i < count; i++) {
        const ScriptMutationRecord *record = &journal->records[i];
        unsigned wanted = script_mutation_record_effects(record);
        /* The reader may test the record's own bits next. */
        if (record->effects != wanted) {
            mutation_facts_violation(site, "record", journal, record, wanted);
            return;
        }
        if ((wanted & ~allowed) != 0) records = false;
    }
    bool facts = (journal->effects & ~allowed) == 0;
    if (records != facts)
        mutation_facts_violation(
            site, records ? "within-by-records-only" : "within-by-facts-only",
            journal, NULL, allowed);
}
