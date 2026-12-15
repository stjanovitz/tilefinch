/* These common names belong to the embedding application. */
enum PageDialogKind { PAGE_DIALOG_CONFIRM };
enum BrowserNavigationPhase { BROWSER_NAVIGATION_PHASE_CONNECTING };

#include <tilefinch/transfers.h>
#include <tilefinch/page_tools.h>
#include <tilefinch/gamepad.h>
#include <tilefinch/advanced.h>
#if __has_include(<tilefinch/bridge.h>)
#include <tilefinch/bridge.h>
#endif
#if __has_include(<tilefinch/streams.h>)
#include <tilefinch/streams.h>
#endif

int main()
{
#ifdef TILEFINCH_BRIDGE_H
    TilefinchBridgeConfig config{};
    tilefinch_bridge_config_init(&config);
    if (config.struct_size != sizeof(config) ||
        tilefinch_bridge_complete({}, {}, TILEFINCH_BRIDGE_OK)) return 1;
#ifdef TILEFINCH_STREAMS_H
    if (tilefinch_bridge_register_stream(&config, nullptr) ||
        tilefinch_stream_complete({}, tilefinch_stream_end(), nullptr)) return 1;
#endif
#endif
    TilefinchGamepadCapture capture{};
    tilefinch_gamepad_capture_init(&capture);
    return !TILEFINCH_COMPATIBLE(0) ||
        tilefinch_gamepad_capture_consumes_browser_input(&capture);
}
