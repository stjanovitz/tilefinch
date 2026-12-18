#include "tilefinch/js_runtime.h"
#include "tilefinch/budget_quickjs.h"
#include "tilefinch/content_blocker.h"
#include "tilefinch/fetch.h"
#include "tilefinch/media_discovery.h"
#include "tilefinch/media_mp3.h"
#include "tilefinch/request_context.h"
#include "tilefinch/resource_integrity.h"
#include "tilefinch/script_admission.h"
#include "tilefinch/script_lazy.h"
#include "tilefinch/style.h"
#include "tilefinch/platform.h"
#include "tilefinch/public_suffix.h"
#include "tilefinch/sha256.h"
#include "tilefinch/web_crypto.h"
#include "tilefinch/text_encoding.h"
#include "tilefinch/url.h"
#include "tilefinch/site_identity.h"
#include "tilefinch/user_agent.h"
#include "tilefinch/work_ledger.h"
#include "tilefinch/script_split.h"
#include "tilefinch/script_census.h"
#include "tilefinch/selector_syntax.h"
#include "tilefinch/text_encoding.h"

#include "js_runtime_internal.h"
#include "tilefinch_compiler.h"
#if defined(TILEFINCH_JSMEM_CENSUS)
#include <stdarg.h>
#if defined(__PSP__)
#include "tilefinch/psp_log.h"
#endif
#endif
#include "js_source_store.h"
#include "image_decode_internal.h"
#include "data_url.h"
#include "tilefinch/image_retarget.h"

#include <stdio.h>
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <errno.h>
#include <zlib.h>
#include <brotli/decode.h>
#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
#include <pspkernel.h>
#endif
#if defined(__linux__)
#endif

#include <quickjs.h>
#include <stb_image.h>
#include <lexbor/dom/interface.h>
#include <lexbor/dom/interfaces/document.h>
#include <lexbor/dom/interfaces/comment.h>
#include <lexbor/dom/interfaces/document_fragment.h>
#include <lexbor/dom/interfaces/element.h>

#include <lexbor/dom/interfaces/node.h>
#include <lexbor/dom/interfaces/text.h>
#include <lexbor/html/interfaces/template_element.h>
#include <lexbor/html/interfaces/element.h>
#include <lexbor/html/serialize.h>

#if defined(CONFIG_PROPERTY_FAULT_TRACE)
static void runtime_configure_property_fault_trace(JSRuntime *runtime);
#endif

/* The runtime remains one translation unit: these ordered private seams keep
   QuickJS/DOM state static while separating responsibilities for review. */
static size_t image_preloads_pending(const ScriptRuntime *runtime);
static void image_preload_cancel_job(ScriptRuntime *runtime);
static void image_preloads_destroy(ScriptRuntime *runtime);
static JSValue js_rt_read_bootstrap_bytecode(
    JSContext *context, Budget *budget,
    const BrowserBootstrapBytecode *bytecode, int extra_flags);
#include "js_runtime/bridge_state.inc"
#include "js_runtime/host_primitives.inc"
#include "js_runtime/game_audio_slots.inc"
#include "js_runtime/evaluation.inc"
#include "js_runtime/dynamic_scripts.inc"
#include "js_runtime/document_state.inc"
#include "js_runtime/heavy_pages.inc"
#include "js_runtime/event_loop.inc"
#include "js_runtime/image_preloads.inc"
#include "js_runtime/result_snapshot.inc"
#include "js_runtime/legacy_surface.inc"
#include "js_runtime/reflected_attributes.inc"
#include "js_runtime/live_node_list.inc"
#include "js_runtime/page_dialogs.inc"
#include "js_runtime/runtime_creation.inc"
#include "js_runtime/document_evaluation.inc"
#include "js_runtime/runtime_loop.inc"
#include "js_runtime/dispatch_state.inc"
#include "js_runtime/destruction_runners.inc"
