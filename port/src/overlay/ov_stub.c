/**
 * ov_stub.c - builds without the overlay (no GE_VIDEO, or the browser, which
 * draws its own page around the game): every port_overlay.h call is a no-op.
 * CMake compiles either this or the overlay itself, never both.
 */
#include "port_overlay.h"

int  portOverlayIsOpen(void) { return 0; }
int  portOverlayCapturesInput(void) { return 0; }
int  portOverlayToast(const char *title, const char *text, int corner, float seconds)
{
    (void) title; (void) text; (void) corner; (void) seconds;
    return 0;
}
int  portOverlayPopup(const char *title, const char *text, const char *const *buttons, int count, int cancelButton)
{
    (void) title; (void) text; (void) buttons; (void) count; (void) cancelButton;
    return 0;
}
int  portOverlayToastHold(const char *title, const char *text, int corner, float seconds,
                          int button, float holdSeconds, const char *holdLabel)
{
    (void) title; (void) text; (void) corner; (void) seconds; (void) button; (void) holdSeconds; (void) holdLabel;
    return 0;
}
int  portOverlayOpenHint(int corner, float seconds) { (void) corner; (void) seconds; return 0; }
int  portOverlayResult(int id) { (void) id; return -2; }
void portOverlayDismiss(int id) { (void) id; }
void portOverlayOpen(int tab, int page) { (void) tab; (void) page; }
void portOverlayClose(void) {}
void portOverlaySetInternet(int on) { (void) on; }
int  portOverlayInternet(void) { return 0; }
int  portOverlayOnEvent(const void *sdlEvent) { (void) sdlEvent; return 0; }
void portOverlayRender(void *window) { (void) window; }
void portOverlaySetBanner(const char *text) { (void) text; }
void portOverlaySimTick(void) {}
int  portOverlayBlocksInput(int anyButtonHeld) { (void) anyButtonHeld; return 0; }
void portOverlaySetSoloMission(int inSoloMission) { (void) inSoloMission; }
int  portOverlayTakeMpSetup(void) { return 0; }
void portOverlayMenuTick(int inStage, int inFrontMenus) { (void) inStage; (void) inFrontMenus; }
