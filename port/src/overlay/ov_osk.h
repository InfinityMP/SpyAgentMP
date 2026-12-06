/**
 * ov_osk.h - the overlay's on-screen keyboard, for its text fields when a
 * controller is in use: A on a field opens it instead of typing into it.
 *
 * After Metroid-Dread-Recomp's (runtime/dread_ui/osk.cpp, commits d4232e3,
 * 4a1eb9f, 783210f, by the same author as this port's overlay): the layouts,
 * filters, cursor and paste are its own; here the keys are ImGui buttons in a
 * modal, so ImGui's gamepad navigation moves between them, drawn as the
 * dossier's typewriter.
 *
 * Controller: stick / d-pad pick a key, A types it, X deletes, Y types a space,
 * LB / RB move the cursor, LT shift, RT the symbols page, START done, B leaves
 * keeping the text. The PC keyboard types into it too (Enter done, Esc leaves).
 */
#ifndef OV_OSK_H
#define OV_OSK_H

#include "imgui.h"

namespace ov {

enum OskFilter { OSK_ANY = 0, OSK_NAME, OSK_HOSTPORT, OSK_NUMBER };

/* right after a text field's ImGui::InputText* (the last item). When a pad
 * activated it, the keyboard opens for it (and the field does not take the
 * typing). Returns true once, when the keyboard is closed with DONE: buf then
 * holds the new text. Leaving with B also writes buf back, returning false. */
bool oskField(const char *label, char *buf, int cap, OskFilter filter = OSK_ANY);

/* draws it, if open; once per frame, after the pages, inside the frame */
void oskDraw();

/* it is up (the pages' own shortcuts wait) */
bool oskOpen();

/* tests (GE_OVERLAY=osk): the next field drawn opens it */
void oskOpenNext();

} /* namespace ov */

#endif
