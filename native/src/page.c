// InfUi (npln infinity/inf_ui.h) over GoldenEye's menu rows (ge_plugin.h): see page.h.
//
// The game asks for the page's rows every frame it shows it (rows()), and tells a press (act()) or a typed text
// (field_set()) afterwards. InfUi is immediate mode: an element returns 1 in the build where it was pressed. So each
// element's id becomes its row's action number (a hash), a press is kept until the next build, and the element with
// that number answers 1 there. All of it runs on the game's menu thread, which is the one thread inf_page needs.
//
// The rows are few (the game's page holds ten at full spacing, sixteen at most) and short (about 38 characters), so
// paragraphs are wrapped into rows, and what the game cannot draw (pictures, QR codes, the policy's text) is left to
// the page's fallbacks: the sign-in address as text, the policy in the browser.
#include "page.h"

#include "mod.h"
#include "plat.h"
#include "infinity/inf.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum {
    ROWS_MAX = 13,   // the page's rows; the game adds Done, and sixteen is its most
    TEXT_MAX = 64,   // the game's custom strings hold 64 characters
    WRAP = 38,       // what fits on one line of the 4:3 page
};

typedef struct Build {
    GePluginRow *out;
    int n, max;
    int disabled;    // InfUi.disabled: what follows is inert
    int full;        // rows were dropped: the page is longer than the game's
} Build;

static char g_text[ROWS_MAX][2][TEXT_MAX];   // the rows' strings, valid until the next rows()
static int g_pressed;                         // the action pressed since the last build; 0 none
static int g_field_action;                    // a FIELD row's new text since the last build
static char g_field_text[256];
static uint64_t g_last_build;                 // plat_ms of the last build; long ago: the page was opened again

static int action_of(const char *id, const char *suffix) {
    uint32_t h = 2166136261u;
    for (const char *s = id; s && *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    for (const char *s = suffix; s && *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return (int)((h & 0x7FFFFFFFu) | 1u);
}

// A row; label and value are copied (cut to what the game draws). NULL when the page is full.
static GePluginRow *add(Build *b, int kind, const char *label, const char *value, int action) {
    if (b->n >= b->max || b->n >= ROWS_MAX) {
        b->full = 1;
        return NULL;
    }
    const int i = b->n++;
    snprintf(g_text[i][0], TEXT_MAX, "%s", label ? label : "");
    snprintf(g_text[i][1], TEXT_MAX, "%s", value ? value : "");
    GePluginRow *r = &b->out[i];
    memset(r, 0, sizeof *r);
    r->kind = kind;
    r->label = g_text[i][0];
    r->value = value && value[0] ? g_text[i][1] : NULL;
    r->action = action;
    return r;
}

// A paragraph as rows of at most WRAP characters, broken at spaces (a word longer than a row, an address, is cut).
static void add_wrapped(Build *b, int kind, const char *text, const char *prefix) {
    char line[WRAP + 8];
    const char *s = text ? text : "";
    int first = 1;
    while (*s) {
        while (*s == ' ') s++;
        if (!*s) break;
        const size_t pre = first && prefix ? strlen(prefix) : 0;
        size_t room = WRAP - pre, len = strlen(s), cut = len;
        if (len > room) {
            cut = room;
            while (cut > 0 && s[cut] != ' ') cut--;
            if (cut == 0) cut = room;   // one long word
        }
        snprintf(line, sizeof line, "%s%.*s", first && prefix ? prefix : "", (int)cut, s);
        if (!add(b, kind, line, NULL, 0)) return;
        s += cut, first = 0;
    }
}

static int pressed(int action) {
    if (!action || g_pressed != action) return 0;
    g_pressed = 0;
    return 1;
}

#define B ((Build *)ctx)

static void u_heading(void *ctx, const char *text) { add(B, GE_ROW_HEADER, text, NULL, 0); }
static void u_section(void *ctx, const char *title) { add(B, GE_ROW_HEADER, title, NULL, 0); }
static void u_text(void *ctx, int tone, const char *text) {
    add_wrapped(B, tone == INF_TONE_WARN || tone == INF_TONE_ERROR ? GE_ROW_WARN : GE_ROW_INFO, text, NULL);
}
static void u_busy(void *ctx, const char *text) { add_wrapped(B, GE_ROW_INFO, text, NULL); }
static void u_spacer(void *ctx, float height) { (void)ctx, (void)height; }
static void u_disabled(void *ctx, int on) { B->disabled = on; }

static int u_card(void *ctx, const char *id, const char *title, const char *text, int tone) {
    (void)tone;
    const int action = action_of(id, NULL);
    char label[TEXT_MAX];
    snprintf(label, sizeof label, "! %s", title ? title : "");
    add(B, GE_ROW_ACTION, label, NULL, action);
    if (text && text[0]) add_wrapped(B, GE_ROW_INFO, text, NULL);
    return pressed(action);
}

static int u_field(void *ctx, const char *id, const char *label, const char *hint, char *buf, int cap, int kind) {
    (void)hint;
    const int action = action_of(id, NULL);
    int got = 0;
    if (g_field_action == action && cap > 0) {
        snprintf(buf, (size_t)cap, "%s", g_field_text);
        g_field_action = 0;
        got = 1;
    }
    char shown[TEXT_MAX];
    snprintf(shown, sizeof shown, "%s:", label ? label : "");
    GePluginRow *r = add(B, B->disabled ? GE_ROW_INFO : GE_ROW_FIELD, shown, buf, action);
    if (r) {
        r->flags = kind == INF_FIELD_PIN ? GE_FIELD_DIGITS | GE_FIELD_PASSWORD : kind == INF_FIELD_ADDRESS ? GE_FIELD_ADDRESS : 0;
        r->max_len = kind == INF_FIELD_NAME ? 16 : kind == INF_FIELD_PIN ? 6 : TEXT_MAX - 1;
        if (r->max_len > cap - 1) r->max_len = cap - 1;
    }
    return got;
}

static int u_button(void *ctx, const char *id, const char *label, int style) {
    (void)style;
    if (B->disabled) {
        add(B, GE_ROW_INFO, label, NULL, 0);
        return 0;
    }
    const int action = action_of(id, NULL);
    add(B, GE_ROW_ACTION, label, NULL, action);
    return pressed(action);
}

static int u_row(void *ctx, const char *id, const char *label, const char *value) {
    if (B->disabled) {
        add(B, GE_ROW_INFO, label, value, 0);
        return 0;
    }
    const int action = action_of(id, NULL);
    add(B, GE_ROW_ACTION, label, value, action);
    return pressed(action);
}

// A question: in place of nothing (the game has no dialog), its title, its text, then yes and Cancel.
static int u_ask(void *ctx, const char *id, const char *title, const char *text, const char *yes, int style) {
    (void)style;
    const int y = action_of(id, ".yes"), n = action_of(id, ".no");
    add_wrapped(B, GE_ROW_WARN, title, NULL);
    if (text && text[0]) add_wrapped(B, GE_ROW_INFO, text, NULL);
    add(B, GE_ROW_ACTION, yes, NULL, y);
    add(B, GE_ROW_ACTION, npln_tr("inf.cancel", "Cancel"), NULL, n);
    return pressed(y) ? 1 : pressed(n) ? -1 : 0;
}

static void u_list_begin(void *ctx, const char *id, const char *empty_text) {
    (void)id, (void)empty_text, (void)ctx;
}
static int u_list_item(void *ctx, const char *id, const char *title, const char *subtitle, const char *detail, int tone,
                       const char *action_text) {
    (void)subtitle, (void)tone, (void)action_text;
    if (B->disabled) {
        add(B, GE_ROW_INFO, title, detail, 0);
        return 0;
    }
    const int action = action_of(id, NULL);
    add(B, GE_ROW_ACTION, title, detail, action);
    return pressed(action);
}
static void u_list_end(void *ctx) { (void)ctx; }

static void u_hero(void *ctx, const InfHero *h) {
    add(B, GE_ROW_HEADER, h->title, NULL, 0);
    if (h->subtitle && h->subtitle[0]) add(B, GE_ROW_INFO, h->subtitle, h->detail, 0);
    else if (h->detail && h->detail[0]) add(B, GE_ROW_INFO, "", h->detail, 0);
}

static int u_copy(void *ctx, const char *text) {
    (void)ctx;
    return plat_clipboard_set(text);
}

// What GoldenEyeXBLAMP keeps, and for whom: under the consent switch.
static void u_privacy_notes(const InfUi *ui) {
    ui->text(ui->ctx, INF_TONE_NORMAL,
             mod_tr("gexblamp.privacy.p1", "Online play is for adults: you must be 18 or older."));
    ui->text(ui->ctx, INF_TONE_NORMAL,
             mod_tr("gexblamp.privacy.p2", "The server keeps your gamertag and the matches you host while they are open."));
}

#undef B

// ---- the GePluginPage
static int page_rows(void *user, GePluginRow *out, int max) {
    (void)user;
    Build b = {.out = out, .max = max - 0};
    const uint64_t now = plat_ms();
    const int opened = g_last_build == 0 || now - g_last_build > 1000;
    g_last_build = now;
    InfUi ui = {
        .ctx = &b, .opened = opened, .play_label = NULL,
        .heading = u_heading, .section = u_section, .text = u_text, .busy = u_busy, .spacer = u_spacer,
        .disabled = u_disabled, .card = u_card, .field = u_field, .button = u_button, .row = u_row, .ask = u_ask,
        .list_begin = u_list_begin, .list_item = u_list_item, .list_end = u_list_end,
        .hero = u_hero, .copy = u_copy, .privacy_notes = u_privacy_notes,
    };
    inf_page(&ui);
    // A press on a row that is no longer there (the page moved on) is forgotten.
    g_pressed = 0;
    g_field_action = 0;
    return b.n;
}

static void page_act(void *user, int action) {
    (void)user;
    g_pressed = action;
}

static void page_field_set(void *user, int action, const char *text) {
    (void)user;
    g_field_action = action;
    snprintf(g_field_text, sizeof g_field_text, "%s", text ? text : "");
}

static const GePluginPage kPage = {
    .size = sizeof(GePluginPage), .user = NULL, .entry = "Online",
    .rows = page_rows, .act = page_act, .field_set = page_field_set,
};

const GePluginPage *gexmp_page(void) { return &kPage; }
