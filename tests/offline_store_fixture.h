#ifndef TILEFINCH_OFFLINE_STORE_FIXTURE_H
#define TILEFINCH_OFFLINE_STORE_FIXTURE_H
#include <stdlib.h>
#include "device_view_fixture.h"
#include "tilefinch/psp_offline_store.h"

/* Unit tests also exercise bare sessions (no page) and existing engines.
   Bind the same core queue as a real device view without creating a second
   browser. A fixture that fails to attach is invalid. */
static void psp_offline_store_init(PspOfflineStore *store, BrowserEngine *engine,
                                    Budget *budget, BrowserSession *session,
                                    const char *directory)
{
    if (!psp_offline_store_attach(store,
            offline_library_test_view(engine, budget, session, directory))) abort();
}
#endif
