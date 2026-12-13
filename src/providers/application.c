/* The native provider is a link-time application extension, not part of
   libtilefinch. All service pointers below are borrowed for the call. */
#include "site_provider.h"
#include "site_preferences.h"
#include "tilefinch/youtube_preferences.h"
#include "tilefinch/app_provider.h"
#include "site_definition.h"
#include "tilefinch/site_identity.h"
#include "tilefinch/ui_language.h"
#include "tilefinch/utf8_encode.h"
#include "tilefinch/platform.h"
#include "tilefinch/url.h"
#include "tilefinch_test_faults.h"
#include "tilefinch_compiler.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <ctype.h>
#include "engine_state.inc"

_Static_assert(sizeof(SiteProviderState) <= SITE_PROVIDER_MAX_BYTES, "provider state");
_Static_assert(_Alignof(SiteProviderState) <= _Alignof(uint64_t), "provider alignment");
const size_t provider_state_bytes = sizeof(SiteProviderState);

static SiteProviderState *provider_state(const BrowserEngine *engine)
{
    return site_host_state(engine);
}

const char provider_search_name[] = "YouTube";
const char provider_search_prefix[] = "https://m.youtube.com/results?search_query=";
const char provider_sign_in[] = "Sign in on YouTube, then retry";
const char provider_refused[] = "YouTube refused it. Try later";
const char provider_fetch_error[] = "YouTube page fetch failed";

#include "preferences.inc"
#include "site.inc"
#include "engine.inc"
#include "hooks.inc"
#include "playback.inc"
#include "details.inc"
