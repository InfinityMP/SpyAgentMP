/**
 * ov_stub.c - builds without the overlay (no GE_VIDEO, or the browser, which
 * draws its own page around the game): every port_overlay.h call is a no-op.
 * CMake compiles either this or the overlay itself, never both.
 */
#include "port_overlay.h"

int  portOverlayIsOpen(void) { return 0; }
void portOverlayOpen(int tab, int page) { (void) tab; (void) page; }
void portOverlayClose(void) {}
int  portOverlayOnEvent(const void *sdlEvent) { (void) sdlEvent; return 0; }
void portOverlayRender(void *window) { (void) window; }
void portOverlaySimTick(void) {}
int  portOverlayBlocksInput(int anyButtonHeld) { (void) anyButtonHeld; return 0; }
void portOverlaySetSoloMission(int inSoloMission) { (void) inSoloMission; }
int  portOverlayTakeMpSetup(void) { return 0; }
