/**
 * port_osk.c - the on-screen keyboard (see port_osk.h).
 *
 * Layout, in the menus' coordinates (viGetX() x viGetY(), 440 x 330):
 *
 *   +--------------------------------+
 *   | TITLE                          |
 *   | [the text_                   ] |
 *   |  1  2  3  4  5  6  7  8  9  0  |   four rows of keys, QWERTY,
 *   |  Q  W  E  R  T  Y  U  I  O  P  |   ten columns
 *   |  A  S  D  F  G  H  J  K  L  -  |
 *   |  Z  X  C  V  B  N  M  .  !  ?  |
 *   | DEL  CAPS SPACE BACK   OK      |   the wide row, two columns each
 *   +--------------------------------+
 *
 * centred on the screen. The keys are drawn in the small font, which has one
 * case, so CAPS stays lit while on; the text itself is drawn in the frontend
 * font, which shows the case typed.
 */
#include <stdio.h>
#include <string.h>
#include <ultra64.h>
#include <bondconstants.h>
#include <bondtypes.h>
#include <joy.h>
#include <music.h>
#include <snd.h>
#include "game/bondview.h"
#include "game/front.h"
#include "game/lv.h"
#include "game/textrelated.h"
#include "port_osk.h"
#include "port_textinput.h"

/* front.c's menu primitives, and the mouse in the menus (video.c) */
extern Gfx *frontPrintText(Gfx *gdl, s32 *x, s32 *y, s8 *text, s32 chars, s32 font, s32 color, s32 viewx, s32 viewy,
                           s32 arg9, s32 arga);
extern s16 viGetX(void);
extern s16 viGetY(void);
extern s32 portMouseMenuPos(f32 *x, f32 *y, f32 left, f32 top, f32 width, f32 height);
extern s32 portMouseClickPressed(void);
extern s32 portConIsOpen(void);

/* ---- layout ------------------------------------------------------------------------------ */

#define COLS           10
#define CHAR_ROWS      4
#define ROW_WIDE       CHAR_ROWS
#define ROWS           (CHAR_ROWS + 1)
#define CELL_W         20
#define CELL_H         11
#define HEAD           32      /* the title and the text field, above the keys */
#define PAD            8       /* the panel's edge to the keys */
#define FIELD_H        16
#define KEYS_W         (COLS * CELL_W)
#define PANEL_W        (KEYS_W + 2 * PAD)
#define PANEL_H        (HEAD + ROWS * CELL_H + 3)

#define COL_EDGE       0x000000C0u   /* the drop-down lists' paper and edge (front.c sheets) */
#define COL_PAPER      0xEDE4C4FFu
#define COL_HOT        0x000000A0u   /* the key lit: white on a dark band */
#define COL_CAPS       0xA00000A0u   /* CAPS while on */
#define COL_CAPS_HOT   0xD00000E0u   /* ...and lit */
#define COL_FIELD      0x00000040u
#define INK            0xFF
#define INK_ON_BAND    (-1)          /* frontPrintText: white */

#define MORE_MARK      "<"           /* the text's head has scrolled off: never a key, never typed */

/* the analog stick steps the lit key: a deliberate push, repeating faster the
 * further it is pushed */
#define STICK_DEAD     18
#define STICK_FULL     70
#define REPEAT_FIRST   0.34f
#define REPEAT_SLOW    0.24f
#define REPEAT_FAST    0.07f

typedef enum Step { STEP_NONE = 0, STEP_RIGHT, STEP_LEFT, STEP_DOWN, STEP_UP } Step;

typedef enum Wide { WIDE_DEL = 0, WIDE_CAPS, WIDE_SPACE, WIDE_BACK, WIDE_OK, WIDE_COUNT } Wide;

/* QWERTY, always: the keys where a keyboard has them */
static const char sKeys[CHAR_ROWS][COLS] = {
    { '1','2','3','4','5','6','7','8','9','0' },
    { 'Q','W','E','R','T','Y','U','I','O','P' },
    { 'A','S','D','F','G','H','J','K','L','-' },
    { 'Z','X','C','V','B','N','M','.','!','?' },
};
static const s32 sWideCol[WIDE_COUNT]  = { 0, 2, 4, 6, 8 };
static const s32 sWideSpan[WIDE_COUNT] = { 2, 2, 2, 2, 2 };
static const char *const sWideText[WIDE_COUNT] = { "DEL\n", "CAPS\n", "SPACE\n", "BACK\n", "OK\n" };

static struct
{
    s32 open;
    s32 armed;             /* every pad button let go since it opened */
    PortOskResult answer;
    PortOskRequest req;
    char title[48];
    char text[PORT_OSK_TEXT_MAX];
    s32 maxLen;
    s32 row;
    s32 col;
    s32 caps;
    Step stickDir;
    f32 stickWait;
    f32 mouseX;            /* the pointer at the last tick: it lights a key only when it MOVES */
    f32 mouseY;
} s;

/* ---- geometry ---------------------------------------------------------------------------- */

static s32 keysLeft(void)
{
    return (viGetX() - KEYS_W) / 2;
}

static s32 keysTop(void)
{
    return (viGetY() - PANEL_H) / 2 + HEAD;
}

static Wide wideAt(s32 col)
{
    s32 i;

    for (i = WIDE_COUNT - 1; i > 0; i--)
    {
        if (col >= sWideCol[i])
        {
            return (Wide) i;
        }
    }
    return WIDE_DEL;
}

static void cellBox(s32 row, s32 col, s32 *x0, s32 *y0, s32 *w)
{
    s32 span = 1;

    if (row == ROW_WIDE)
    {
        const Wide b = wideAt(col);
        col = sWideCol[b];
        span = sWideSpan[b];
    }
    *x0 = keysLeft() + col * CELL_W;
    *y0 = keysTop() + row * CELL_H;
    *w = span * CELL_W;
}

/* the y that puts a glyph's ink in the middle of a box (frontPrintText's y is the line's top) */
static s32 inkY(const struct fontchar *chars, s32 boxTop, s32 boxH)
{
    const struct fontchar *fc = &chars['A' - 0x21];

    return boxTop + ((boxH - fc->height) / 2) - fc->baseline;
}

/* ---- the text ---------------------------------------------------------------------------- */

static void playClick(void)
{
    sndPlaySfx(g_musicSfxBufferPtr, OPTION_CLICK2_SFX, 0);
}

static s32 allowed(char c)
{
    if (c < 0x20 || c >= 0x7F || c == MORE_MARK[0])
    {
        return 0;
    }
    return (s.req.allow != NULL) ? s.req.allow(c) : 1;
}

static s32 usable(void)
{
    const char *t;

    if (s.req.allowEmpty)
    {
        return 1;
    }
    for (t = s.text; *t != '\0'; t++)
    {
        if (*t != ' ')
        {
            return 1;
        }
    }
    return 0;
}

static void append(char c)
{
    const s32 n = (s32) strlen(s.text);

    if (n < s.maxLen && allowed(c))
    {
        s.text[n] = c;
        s.text[n + 1] = '\0';
    }
}

static void backspace(void)
{
    const s32 n = (s32) strlen(s.text);

    if (n > 0)
    {
        s.text[n - 1] = '\0';
    }
}

static void finish(PortOskResult answer)
{
    s.answer = answer;
    sndPlaySfx(g_musicSfxBufferPtr, (answer == PORT_OSK_ACCEPTED) ? DOOR_METAL_CLOSE2_SFX : GUN_M60AMMGUN_3_SFX, 0);
}

static void lightOk(void)
{
    s.row = ROW_WIDE;
    s.col = sWideCol[WIDE_OK];
}

/* the key that is lit, pressed */
static void press(void)
{
    if (s.row < CHAR_ROWS)
    {
        char c = sKeys[s.row][s.col];

        if (!s.caps && c >= 'A' && c <= 'Z')
        {
            c = (char) (c - 'A' + 'a');
        }
        append(c);
        playClick();
        return;
    }
    switch (wideAt(s.col))
    {
        case WIDE_DEL:
            backspace();
            playClick();
            break;
        case WIDE_CAPS:
            s.caps = !s.caps;
            playClick();
            break;
        case WIDE_SPACE:
            append(' ');
            playClick();
            break;
        case WIDE_BACK:
            finish(PORT_OSK_CANCELLED);
            break;
        default:
            if (usable())
            {
                finish(PORT_OSK_ACCEPTED);
            }
            break;
    }
}

/* ---- moving the lit key ------------------------------------------------------------------- */

static void step(Step dir)
{
    switch (dir)
    {
        case STEP_RIGHT:
            /* on the wide row: the NEXT button's first column */
            s.col = (s.row == ROW_WIDE) ? sWideCol[wideAt(s.col)] + sWideSpan[wideAt(s.col)] : s.col + 1;
            break;
        case STEP_LEFT:  s.col--;                          break;
        case STEP_DOWN:  s.row = (s.row + 1) % ROWS;        break;
        case STEP_UP:    s.row = (s.row + ROWS - 1) % ROWS; break;
        default:         return;
    }
    if (s.col < 0)
    {
        s.col = COLS - 1;
    }
    if (s.col >= COLS)
    {
        s.col = 0;
    }
    if (s.row == ROW_WIDE)
    {
        s.col = sWideCol[wideAt(s.col)];   /* a wide button is lit from its start */
    }
    playClick();
}

static Step stickDirection(s32 *magnitude)
{
    const s32 x = joyGetStickX(s.req.pad);
    const s32 y = joyGetStickY(s.req.pad);
    const s32 mx = (x < 0) ? -x : x;
    const s32 my = (y < 0) ? -y : y;

    *magnitude = (mx < my) ? my : mx;
    if (*magnitude <= STICK_DEAD)
    {
        return STEP_NONE;
    }
    return (mx < my) ? ((y > 0) ? STEP_UP : STEP_DOWN) : ((x > 0) ? STEP_RIGHT : STEP_LEFT);
}

/* the stick: one step per new push, then repeats while held */
static Step stickStep(void)
{
    s32 magnitude;
    const Step dir = stickDirection(&magnitude);
    f32 t;

    if (dir == STEP_NONE)
    {
        s.stickDir = STEP_NONE;
        return STEP_NONE;
    }
    if (dir != s.stickDir)
    {
        s.stickDir = dir;
        s.stickWait = REPEAT_FIRST;
        return dir;
    }
    s.stickWait -= g_GlobalTimerDelta / 60.0f;   /* the delta is in 60 Hz fields */
    if (s.stickWait > 0.0f)
    {
        return STEP_NONE;
    }
    if (magnitude > STICK_FULL)
    {
        magnitude = STICK_FULL;
    }
    t = (f32) (magnitude - STICK_DEAD) / (f32) (STICK_FULL - STICK_DEAD);
    s.stickWait = REPEAT_SLOW + (REPEAT_FAST - REPEAT_SLOW) * t;
    return dir;
}

/* the D-pad and C buttons step once a press; the stick repeats */
static void padMoves(void)
{
    const s32 pad = s.req.pad;
    Step dir = STEP_NONE;

    if (joyGetButtonsPressedThisFrame(pad, R_JPAD | R_CBUTTONS))      dir = STEP_RIGHT;
    else if (joyGetButtonsPressedThisFrame(pad, L_JPAD | L_CBUTTONS)) dir = STEP_LEFT;
    else if (joyGetButtonsPressedThisFrame(pad, D_JPAD | D_CBUTTONS)) dir = STEP_DOWN;
    else if (joyGetButtonsPressedThisFrame(pad, U_JPAD | U_CBUTTONS)) dir = STEP_UP;

    if (dir != STEP_NONE)
    {   /* the same push may be on the stick too (WASD drive both): already seen */
        s32 magnitude;
        s.stickDir = stickDirection(&magnitude);
        s.stickWait = REPEAT_FIRST;
    }
    else
    {
        dir = stickStep();
    }
    step(dir);
}

/* ---- the three ways in ----------------------------------------------------------------------- */

static void keyboardInput(void)
{
    s32 guard;

    for (guard = 0; guard < 16 && s.answer == PORT_OSK_RUNNING; guard++)
    {
        char c = 0;
        s32 key = 0;

        portTextInputPoll(&c, &key);
        if (c == 0 && key == 0)
        {
            return;
        }
        if (c != 0)
        {
            append(c);
            lightOk();   /* typed, then Return: done */
            continue;
        }
        switch (key)
        {
            case PORTTEXT_BACKSPACE: backspace();                   break;
            case PORTTEXT_ACCEPT:    press();                       break;
            case PORTTEXT_CANCEL:    finish(PORT_OSK_CANCELLED);    break;
            case PORTTEXT_UP:        step(STEP_UP);                 break;
            case PORTTEXT_DOWN:      step(STEP_DOWN);               break;
            case PORTTEXT_LEFT:      step(STEP_LEFT);               break;
            case PORTTEXT_RIGHT:     step(STEP_RIGHT);              break;
            default:                                                break;
        }
    }
}

/* the pointer lights the key under it when it moves; a click presses it.
 * Returns 1 when it clicked (that click's A is not a second press). */
static s32 mouseInput(void)
{
    const s32 clicked = portMouseClickPressed();
    s32 moved = 0;
    f32 x = s.mouseX;
    f32 y = s.mouseY;
    s32 r, c;

    if (!portConIsOpen()
        && portMouseMenuPos(&x, &y, getPlayer_c_screenleft(), getPlayer_c_screentop(),
                            getPlayer_c_screenwidth(), getPlayer_c_screenheight()))
    {
        moved = (x != s.mouseX) || (y != s.mouseY);
        s.mouseX = x;
        s.mouseY = y;
    }
    if (!moved && !clicked)
    {
        return 0;
    }
    for (r = 0; r < ROWS; r++)
    {
        for (c = 0; c < COLS; c++)
        {
            s32 x0, y0, w;

            cellBox(r, c, &x0, &y0, &w);
            if (s.mouseX >= (f32) x0 && s.mouseX < (f32) (x0 + w) && s.mouseY >= (f32) y0
                && s.mouseY < (f32) (y0 + CELL_H))
            {
                s.row = r;
                s.col = (r == ROW_WIDE) ? sWideCol[wideAt(c)] : c;
                if (clicked)
                {
                    press();
                }
                return clicked;   /* one hit: a wide key's box is every column it spans */
            }
        }
    }
    return clicked;
}

static void padButtons(s32 clicked)
{
    const s32 pad = s.req.pad;

    if (s.answer != PORT_OSK_RUNNING)
    {
        return;
    }
    if (!s.armed)
    {   /* the press that opened it (or any still held) is not a key */
        s.armed = joyGetButtons(pad, A_BUTTON | Z_TRIG | B_BUTTON | START_BUTTON) == 0;
        return;
    }
    if (joyGetButtonsPressedThisFrame(pad, START_BUTTON))
    {
        lightOk();
        press();
    }
    else if (!clicked && joyGetButtonsPressedThisFrame(pad, A_BUTTON | Z_TRIG))
    {   /* a click is the mouse's (which is also A in the menus): pressed once */
        press();
    }
    else if (joyGetButtonsPressedThisFrame(pad, B_BUTTON))
    {
        finish(PORT_OSK_CANCELLED);
    }
}

/* ---- public ------------------------------------------------------------------------------- */

void portOskOpen(const PortOskRequest *request)
{
    portOskClose();
    memset(&s, 0, sizeof(s));
    s.req = *request;
    s.req.title = NULL;   /* copied below: the caller's may not live */
    s.req.start = NULL;
    snprintf(s.title, sizeof(s.title), "%s", (request->title != NULL) ? request->title : "NAME");
    snprintf(s.text, sizeof(s.text), "%s", (request->start != NULL) ? request->start : "");
    s.maxLen = (request->maxLen > 0 && request->maxLen < PORT_OSK_TEXT_MAX) ? request->maxLen : PORT_OSK_TEXT_MAX - 1;
    s.text[s.maxLen] = '\0';
    s.row = 1;   /* on A */
    s.caps = 1;
    s.mouseX = cursor_h_pos;
    s.mouseY = cursor_v_pos;
    (void) portMouseClickPressed();   /* the click that opened it is not a key */
    portTextInputStart();             /* typing types, from the first key */
    s.open = 1;
}

void portOskClose(void)
{
    if (s.open)
    {
        portTextInputStop();
        s.open = 0;
    }
}

s32 portOskIsOpen(void)
{
    return s.open;
}

const char *portOskText(void)
{
    return s.text;
}

PortOskResult portOskTick(void)
{
    s32 clicked;

    if (!s.open)
    {
        return PORT_OSK_RUNNING;
    }
    keyboardInput();
    if (s.answer == PORT_OSK_RUNNING)
    {
        padMoves();
    }
    clicked = (s.answer == PORT_OSK_RUNNING) ? mouseInput() : 0;
    padButtons(clicked);
    if (s.answer != PORT_OSK_RUNNING)
    {
        portOskClose();
    }
    return s.answer;
}

/* ---- drawing ------------------------------------------------------------------------------ */

static Gfx *printSmall(Gfx *DL, s32 x, s32 y, const char *text, s32 colour)
{
    return frontPrintText(DL, &x, &y, (s8 *) text, (s32) ptrFontBankGothicChars, (s32) ptrFontBankGothic, colour,
                          viGetX(), viGetY(), 0, 0);
}

/* the text, its caret, and the head marked when it has scrolled off */
static Gfx *drawField(Gfx *DL)
{
    const s32 left = keysLeft();
    const s32 top = keysTop() - (HEAD / 2) - 1;
    const s32 room = KEYS_W - 8;
    char raw[PORT_OSK_TEXT_MAX + 4];
    char shown[PORT_OSK_TEXT_MAX + 8];
    const char *tail = raw;
    s32 h, w;
    s32 x, y;

    snprintf(raw, sizeof(raw), "%s_\n", s.text);
    textMeasure(&h, &w, raw, ptrFontZurichBoldChars, ptrFontZurichBold, 0);
    if (w <= room)
    {
        snprintf(shown, sizeof(shown), "%s", raw);
    }
    else
    {
        s32 mh, mw;

        textMeasure(&mh, &mw, MORE_MARK "\n", ptrFontZurichBoldChars, ptrFontZurichBold, 0);
        while (mw + w > room && tail[0] != '\0' && tail[1] != '\0')
        {
            tail++;
            textMeasure(&h, &w, (char *) tail, ptrFontZurichBoldChars, ptrFontZurichBold, 0);
        }
        snprintf(shown, sizeof(shown), MORE_MARK "%s", tail);
    }
    DL = microcode_constructor_related_to_menus(DL, left, top, left + KEYS_W - 2, top + FIELD_H, COL_FIELD);
    x = left + 3;
    y = inkY(ptrFontZurichBoldChars, top, FIELD_H);
    return frontPrintText(DL, &x, &y, (s8 *) shown, (s32) ptrFontZurichBoldChars, (s32) ptrFontZurichBold, INK_ON_BAND,
                          viGetX(), viGetY(), 0, 0);
}

static Gfx *drawKey(Gfx *DL, s32 r, s32 c)
{
    const s32 lit = (r == s.row) && ((r == ROW_WIDE) ? (wideAt(c) == wideAt(s.col)) : (c == s.col));
    const s32 capsOn = (r == ROW_WIDE) && (wideAt(c) == WIDE_CAPS) && s.caps;
    char label[4];
    const char *text = label;
    u32 band = 0;
    s32 x0, y0, w, th, tw;

    if (r == ROW_WIDE)
    {
        text = sWideText[wideAt(c)];
    }
    else
    {
        label[0] = sKeys[r][c];
        label[1] = '\n';
        label[2] = '\0';
    }
    if (capsOn)
    {
        band = lit ? COL_CAPS_HOT : COL_CAPS;
    }
    else if (lit)
    {
        band = COL_HOT;
    }
    cellBox(r, c, &x0, &y0, &w);
    if (band != 0)
    {
        DL = microcode_constructor_related_to_menus(DL, x0, y0 - 1, x0 + w - 2, y0 + CELL_H - 2, band);
    }
    textMeasure(&th, &tw, (char *) text, ptrFontBankGothicChars, ptrFontBankGothic, 0);
    return printSmall(DL, x0 + ((w - 2 - tw) / 2), inkY(ptrFontBankGothicChars, y0 - 1, CELL_H - 1), text,
                      (band != 0) ? INK_ON_BAND : INK);
}

Gfx *portOskDraw(Gfx *DL)
{
    const s32 left = keysLeft() - PAD;
    const s32 top = keysTop() - HEAD;
    s32 r, c;

    if (!s.open)
    {
        return DL;
    }
    DL = microcode_constructor(DL);
    gDPSetScissor(DL++, G_SC_NON_INTERLACE, 0, 0, viGetX(), viGetY());   /* a screen may have left one set */
    DL = microcode_constructor_related_to_menus(DL, left, top, left + PANEL_W, top + PANEL_H, COL_EDGE);
    DL = microcode_constructor_related_to_menus(DL, left + 1, top + 1, left + PANEL_W - 1, top + PANEL_H - 1, COL_PAPER);
    DL = microcode_constructor(DL);
    DL = printSmall(DL, keysLeft(), top + 3, s.title, INK);
    DL = drawField(DL);
    for (r = 0; r < ROWS; r++)
    {
        for (c = 0; c < COLS; c++)
        {
            if (r == ROW_WIDE && c != sWideCol[wideAt(c)])
            {
                continue;   /* a wide key is drawn once, at its start */
            }
            DL = drawKey(DL, r, c);
        }
    }
    return microcode_constructor(DL);
}
