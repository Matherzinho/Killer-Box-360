// ki360: the options the menu shows and ki_opcoes.cfg keeps, shared by ki_main.c and ki360_menu.cpp.
#ifndef KI_OPTIONS_H
#define KI_OPTIONS_H

#ifdef __cplusplus
extern "C" {
#endif

enum { O_LANGUAGE, O_DIFFICULTY, O_BLOOD, O_BLOOD_COLOUR, O_FINISHING, O_COINS, O_DEMO_SOUND, O_TRAINING, O_FILTER, O_WIDE, O_LINES, O_FPS,
	O_LAYOUT, O_RUMBLE, O_VOLUME, O_FAST_BOOT,
	// The six attacks' buttons, in the game's order: quick, medium and fierce punch, then the kicks. Each holds a BTN_*.
	O_MAP_HQ, O_MAP_HM, O_MAP_HF, O_MAP_LQ, O_MAP_LM, O_MAP_LF, OPTIONS };
enum { LANG_PT, LANG_EN, LANG_ES, LANG_IT, LANG_FR, LANGS };
enum { BTN_A, BTN_B, BTN_X, BTN_Y, BTN_LB, BTN_RB, BTN_LT, BTN_RT, BTN_NONE, BUTTONS };
enum { LAYOUTS = 3 };
// What the menu returns: go on, choose the other game, leave.
enum { PAUSE_RESUME, PAUSE_OTHER_GAME, PAUSE_QUIT, PAUSE_ACTIONS };

int ki_opt(int i);
void ki_opt_put(int i, int v);
int ki_opt_count(int i);
const char *ki_opt_label(int i);          // in the menu's language
const char *ki_opt_value(int i, int v);   // the same
void ki_opt_defaults(void);               // all but the language
void ki_layout_apply(int layout);         // one of the three ready-made button layouts into O_MAP_*
int ki_layout_now(void);                  // which of them the buttons match, LAYOUTS if none

// ki360_menu.cpp: Dear ImGui into Xenos, over whatever the frame drew before.
void ki_ui_init(void);
void ki_ui_open(int in_game);
// One frame of the menu: the D-pad (IN_UP/DOWN/LEFT/RIGHT bits, as ki_main's pad gives them) and the pad's raw buttons in;
// -1 while it stays open, else a PAUSE_*.
int ki_ui_frame(unsigned dirs, unsigned buttons);

#ifdef __cplusplus
}
#endif
#endif
