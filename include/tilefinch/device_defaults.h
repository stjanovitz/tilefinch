#ifndef TILEFINCH_DEVICE_DEFAULTS_H
#define TILEFINCH_DEVICE_DEFAULTS_H

/* The PSP application's page configuration: the defaults of its boot.cfg
   (src/psp_boot_config.c) and the fixed limits it gives the engine
   (browser_config_apply_psp_app_defaults). This is the one source of truth
   for the PSP app, the host lab's `--psp-profile realistic` and the
   embedder's BROWSER_PSP_MEMORY_REALISTIC, so a lab replay admits what the
   device admits. Page and voice work share the whole 32 MiB envelope. */
#define BROWSER_PSP_APP_MEMORY_LIMIT_MB 32u
#define BROWSER_PSP_APP_SCRIPT_HEAP_MB 5u
#define BROWSER_PSP_APP_INSTALLED_APP_HEAP_MB 9u
/* QuickJS boot allowance above the heap, returned after the post-boot
   collection (TILEFINCH_JS_BOOT_WINDOW_KB). */
#define BROWSER_PSP_APP_SCRIPT_BOOT_WINDOW_KB 4096u
/* Sanity ceilings on page source, not size policy: a script is admitted
   when its compile working set fits the realm's heap and growth while the
   presentation reserve stays free (include/tilefinch/script_admission.h).
   boot.cfg's file_kb can move the per-script ceiling; the realm clamps it
   at SCRIPT_REALM_MAXIMUM_FILE_BYTES (8 MiB). */
#define BROWSER_PSP_APP_SCRIPT_TOTAL_MB 16u
#define BROWSER_PSP_APP_SCRIPT_FILE_KB 4096u
#define BROWSER_PSP_APP_SCRIPT_COUNT 512u
#define BROWSER_PSP_APP_SCRIPT_TIMEOUT_MS 60000u
#define BROWSER_PSP_APP_GC_GROWTH_PERCENT 150u
#define BROWSER_PSP_APP_JS_ARRAY_CAP_KB 4096u
#define BROWSER_PSP_APP_HISTORY_CAPACITY 4u
/* Installed games can retain source plus a source-bound, one-launch
   compiler accelerator; Treadline's 603 KiB cold working set fits. */
#define BROWSER_PSP_APP_SESSION_CACHE_BYTES (640u * 1024u)
/* The runaway-response guard, not a page-size policy (a watch page's HTML
   can approach 2 MiB). */
#define BROWSER_PSP_APP_DOCUMENT_BYTES (8u * 1024u * 1024u)
/* A page navigation's whole deadline, and each script and subresource
   request's. */
#define BROWSER_PSP_APP_NAVIGATION_TIMEOUT_MS 30000L
#define BROWSER_PSP_APP_NETWORK_TIMEOUT_MS 15000L
/* Match the existing bounded document ledger, including late component
   chunks. These are request/input ceilings; parse admission still reserves
   layout headroom inside the unchanged shared page Budget. */
#define BROWSER_PSP_APP_STYLESHEETS 64u
#define BROWSER_PSP_APP_STYLESHEET_BYTES (3u * 1024u * 1024u)
#define BROWSER_PSP_APP_STYLESHEET_FILE_BYTES (768u * 1024u)
#define BROWSER_PSP_APP_IMAGES 24u
#define BROWSER_PSP_APP_IMAGE_BYTES (1536u * 1024u)
#define BROWSER_PSP_APP_IMAGE_FILE_BYTES (512u * 1024u)
#define BROWSER_PSP_APP_DECODED_IMAGE_BYTES (3u * 1024u * 1024u)

#endif
