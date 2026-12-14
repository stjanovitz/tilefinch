/* These common names belong to the embedding application. */
enum PageDialogKind { PAGE_DIALOG_CONFIRM };
enum BrowserNavigationPhase { BROWSER_NAVIGATION_PHASE_CONNECTING };

#include <tilefinch/transfers.h>
#include <tilefinch/page_tools.h>
#include <tilefinch/gamepad.h>
#include <tilefinch/advanced.h>

int main()
{
    TilefinchGamepadCapture capture{};
    tilefinch_gamepad_capture_init(&capture);
    return !TILEFINCH_COMPATIBLE(0) ||
        tilefinch_gamepad_capture_consumes_browser_input(&capture);
}
