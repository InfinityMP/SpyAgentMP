/**
 * port_textinput.h - typing text in the menus (video.c).
 *
 * Start a session, poll once per frame until nothing comes back, stop when
 * done. Each poll yields one typed character (*chr) or one editing key
 * (*key = PORTTEXT_*), oldest first.
 */
#ifndef PORT_TEXTINPUT_H
#define PORT_TEXTINPUT_H

#include <ultra64.h>

#define PORTTEXT_BACKSPACE 1
#define PORTTEXT_ACCEPT    2
#define PORTTEXT_CANCEL    3
#define PORTTEXT_UP        4   /* the arrows: not text, so a keyboard can still move */
#define PORTTEXT_DOWN      5
#define PORTTEXT_LEFT      6
#define PORTTEXT_RIGHT     7

void portTextInputStart(void);
void portTextInputStop(void);
s32  portTextInputActive(void);
void portTextInputPoll(char *chr, s32 *key);

#endif /* PORT_TEXTINPUT_H */
