// ki360: Killer Instinct and Killer Instinct 2 on the Xbox 360, from the player's own files.
// Port para Xbox 360 feito por Matherzin, baseado no UltraCombo (MIT).
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "adjust.h"
#include "cpu.h"
#include "game.h"
#include "ide.h"
// ide.c, on the disk's core: the whole CHD read into memory while it has nothing else to do.
extern bool ide_preload;
extern volatile int ide_preload_state;
extern volatile uint64_t ide_preload_ticks;
extern volatile uint32_t ide_preload_mb;
#include "jit.h"
#include "ki_options.h"
#include "KillerInstinct_shaders.h"
#include "mem.h"
#include "rec.h"
#include "sound.h"
#include "xsdk/audio.h"
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/present.h"
#include "xsdk/shader.h"
#include "xsdk/system.h"
#include "xsdk/text.h"
#include "xsdk/texture.h"
#include "xsdk/thread.h"
#include "xsdk/xam.h"

#define MINIZ_NO_STDIO
#define MINIZ_NO_TIME
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ARCHIVE_WRITING_APIS
#include "third_party/libchdr/deps/miniz-3.1.2/miniz.h"

#define CPU_HZ 100000000.0
#define FRAME_HZ_ARCADE 58.9634
#define LINES 261
#define VISIBLE_LINES 240
#define CYCLES_PER_LINE ((int)(CPU_HZ / FRAME_HZ_ARCADE / LINES))

static inline uint64_t ticks(void) { return __builtin_ppc_get_timebase(); }
#define TICKS_MS (49875.0)

static bool file_there(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (f) fclose(f);
	return f != NULL;
}

// A flag file beside the .xex: for tests.
static int flag_file(const char *name, int if_absent)
{
	char path[128];
	snprintf(path, sizeof path, "game:\\%s", name);
	FILE *f = fopen(path, "rb");
	if (!f) return if_absent;
	int v = 1;
	if (fscanf(f, "%d", &v) != 1) v = 1;
	fclose(f);
	return v;
}

// ---- the options: ki_opcoes.cfg beside the .xex, key=value, chosen in the menu ----
static const char *const names_language[] = { "Portugu\xc3\xaas", "English", "Espa\xc3\xb1ol", "Italiano", "Fran\xc3\xa7""ais" };
static const char *const names_yes_no[] = { "N\xc3\xa3o", "Sim" };
static const char *const names_difficulty[] = { "N\xc3\xa3o mudar", "Muito f\xc3\xa1""cil", "F\xc3\xa1""cil", "M\xc3\xa9""dio", "Dif\xc3\xad""cil", "Muito dif\xc3\xad""cil" };
static const char *const names_blood[] = { "Nenhum", "Pouco", "M\xc3\xa9""dio", "Muito" };
static const char *const names_blood_colour[] = { "Vermelho", "Branco" };
static const char *const names_coins[] = { "Jogo livre", "Com fichas (Back)" };
static const char *const names_filter[] = { "Bilinear n\xc3\xadtido", "Pixels n\xc3\xadtidos", "Bilinear comum", "Catmull-Rom", "Scale3x" };
static const char *const names_wide[] = { "4:3", "16:9" };
static const char *const names_lines[] = { "N\xc3\xa3o", "Leves", "M\xc3\xa9""dias", "Fortes", "CRT" };
static const char *const names_layout[] = { "X Y RB / A B RT", "A B RT / X Y RB", "X Y LT / A B RT" };
static const char *const names_buttons[] = { "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Nenhum" };
static const char *const names_volume[] = { "0%", "10%", "20%", "30%", "40%", "50%", "60%", "70%", "80%", "90%", "100%",
	"110%", "120%", "130%", "140%", "150%", "160%", "170%", "180%", "190%", "200%", "210%", "220%", "230%", "240%", "250%", "260%",
	"270%", "280%", "290%", "300%" };
static const struct { const char *key, *label; int start, count; const char *const *names; } option_info[OPTIONS] = {
	[O_LANGUAGE] = { "idioma", "Idioma", 0, LANGS, names_language },
	[O_DIFFICULTY] = { "dificuldade", "Dificuldade", 0, 6, names_difficulty },
	[O_BLOOD] = { "sangue", "Sangue", 3, 4, names_blood },
	[O_BLOOD_COLOUR] = { "cor_sangue", "Cor do sangue (KI1)", 0, 2, names_blood_colour },
	[O_FINISHING] = { "golpes_finais", "Golpes finais", 1, 2, names_yes_no },
	[O_COINS] = { "fichas", "Cr\xc3\xa9""ditos", 0, 2, names_coins },
	[O_DEMO_SOUND] = { "som_demo", "Som na demonstra\xc3\xa7\xc3\xa3o", 1, 2, names_yes_no },
	[O_TRAINING] = { "treino", "Treino: vida volta, tempo para", 0, 2, names_yes_no },
	[O_FILTER] = { "filtro_imagem", "Filtro da imagem", 0, 5, names_filter },
	[O_WIDE] = { "proporcao", "Propor\xc3\xa7\xc3\xa3o", 0, 2, names_wide },
	[O_LINES] = { "scanlines", "Scanlines", 0, 5, names_lines },
	[O_FPS] = { "fps", "Mostrar FPS", 0, 2, names_yes_no },
	[O_LAYOUT] = { "botoes", "Socos / chutes", 0, 3, names_layout },
	[O_RUMBLE] = { "vibracao", "Vibrar ao apanhar", 0, 2, names_yes_no },
	[O_VOLUME] = { "volume_jogo", "Volume", 20, 31, names_volume },
	[O_FAST_BOOT] = { "inicio_rapido", "In\xc3\xad""cio r\xc3\xa1pido", 1, 2, names_yes_no },
	[O_MAP_HQ] = { "soco_rapido", "Soco r\xc3\xa1pido", BTN_X, BUTTONS, names_buttons },
	[O_MAP_HM] = { "soco_medio", "Soco m\xc3\xa9""dio", BTN_Y, BUTTONS, names_buttons },
	[O_MAP_HF] = { "soco_forte", "Soco forte", BTN_RB, BUTTONS, names_buttons },
	[O_MAP_LQ] = { "chute_rapido", "Chute r\xc3\xa1pido", BTN_A, BUTTONS, names_buttons },
	[O_MAP_LM] = { "chute_medio", "Chute m\xc3\xa9""dio", BTN_B, BUTTONS, names_buttons },
	[O_MAP_LF] = { "chute_forte", "Chute forte", BTN_RT, BUTTONS, names_buttons },
};
static int opt[OPTIONS];

// The screens' words: Portuguese, English, Spanish, Italian, French. Each text is looked up by its Portuguese; one not here
// stays as it is. A hex escape runs on through any letter a-f, hence the "" after each one that a hex digit follows.
static const char *const words[][LANGS] = {
	{ "Idioma", "Language", "Idioma", "Lingua", "Langue" },
	{ "Dificuldade", "Difficulty", "Dificultad", "Difficolt\xc3\xa0", "Difficult\xc3\xa9" },
	{ "Sangue", "Blood", "Sangre", "Sangue", "Sang" },
	{ "Cor do sangue (KI1)", "Blood colour (KI1)", "Color de la sangre (KI1)", "Colore del sangue (KI1)", "Couleur du sang (KI1)" },
	{ "Golpes finais", "Finishing moves", "Golpes finales", "Mosse finali", "Coups de gr\xc3\xa2""ce" },
	{ "Cr\xc3\xa9""ditos", "Credits", "Cr\xc3\xa9""ditos", "Crediti", "Cr\xc3\xa9""dits" },
	{ "Som na demonstra\xc3\xa7\xc3\xa3o", "Sound in the demo", "Sonido en la demostraci\xc3\xb3n", "Suono nella demo", "Son pendant la d\xc3\xa9mo" },
	{ "Treino: vida volta, tempo para", "Training: endless health/time", "Pr\xc3\xa1""ctica: vida/reloj infinitos",
	  "Allenamento: vita/tempo infiniti", "Entra\xc3\xaenement: vie/temps infinis" },
	{ "Filtro da imagem", "Picture filter", "Filtro de imagen", "Filtro immagine", "Filtre d'image" },
	{ "Propor\xc3\xa7\xc3\xa3o", "Aspect ratio", "Proporci\xc3\xb3n", "Proporzioni", "Format d'image" },
	{ "Mostrar FPS", "Show FPS", "Mostrar FPS", "Mostra FPS", "Afficher les FPS" },
	{ "Socos / chutes", "Punches / kicks", "Pu\xc3\xb1""etazos / patadas", "Pugni / calci", "Poings / pieds" },
	{ "Vibrar ao apanhar", "Rumble when hit", "Vibrar al recibir golpes", "Vibra quando colpito", "Vibrer si touch\xc3\xa9" },
	{ "Volume", "Volume", "Volumen", "Volume", "Volume" },
	{ "In\xc3\xad""cio r\xc3\xa1pido", "Quick start", "Inicio r\xc3\xa1pido", "Avvio rapido", "D\xc3\xa9marrage rapide" },
	{ "N\xc3\xa3o", "No", "No", "No", "Non" },
	{ "Soco r\xc3\xa1pido", "Quick punch", "Pu\xc3\xb1""etazo r\xc3\xa1pido", "Pugno rapido", "Poing rapide" },
	{ "Soco m\xc3\xa9""dio", "Medium punch", "Pu\xc3\xb1""etazo medio", "Pugno medio", "Poing moyen" },
	{ "Soco forte", "Fierce punch", "Pu\xc3\xb1""etazo fuerte", "Pugno forte", "Poing fort" },
	{ "Chute r\xc3\xa1pido", "Quick kick", "Patada r\xc3\xa1pida", "Calcio rapido", "Pied rapide" },
	{ "Chute m\xc3\xa9""dio", "Medium kick", "Patada media", "Calcio medio", "Pied moyen" },
	{ "Chute forte", "Fierce kick", "Patada fuerte", "Calcio forte", "Pied fort" },
	{ "Sim", "Yes", "S\xc3\xad", "S\xc3\xac", "Oui" },
	{ "N\xc3\xa3o mudar", "Don't change", "No cambiar", "Non cambiare", "Ne pas changer" },
	{ "Muito f\xc3\xa1""cil", "Very easy", "Muy f\xc3\xa1""cil", "Molto facile", "Tr\xc3\xa8s facile" },
	{ "F\xc3\xa1""cil", "Easy", "F\xc3\xa1""cil", "Facile", "Facile" },
	{ "M\xc3\xa9""dio", "Medium", "Medio", "Medio", "Moyen" },
	{ "Dif\xc3\xad""cil", "Hard", "Dif\xc3\xad""cil", "Difficile", "Difficile" },
	{ "Muito dif\xc3\xad""cil", "Very hard", "Muy dif\xc3\xad""cil", "Molto difficile", "Tr\xc3\xa8s difficile" },
	{ "Nenhum", "None", "Nada", "Nessuno", "Aucun" },
	{ "Pouco", "A little", "Poca", "Poco", "Peu" },
	{ "Muito", "A lot", "Mucha", "Molto", "Beaucoup" },
	{ "Vermelho", "Red", "Roja", "Rosso", "Rouge" },
	{ "Branco", "White", "Blanca", "Bianco", "Blanc" },
	{ "Jogo livre", "Free play", "Juego libre", "Gioco libero", "Jeu libre" },
	{ "Com fichas (Back)", "Coins (Back)", "Con fichas (Back)", "A gettoni (Back)", "Avec cr\xc3\xa9""dits (Back)" },
	{ "Bilinear n\xc3\xadtido", "Sharp bilinear", "Bilineal n\xc3\xadtido", "Bilineare nitido", "Bilin\xc3\xa9""aire net" },
	{ "Pixels n\xc3\xadtidos", "Sharp pixels", "P\xc3\xadxeles n\xc3\xadtidos", "Pixel nitidi", "Pixels nets" },
	{ "Bilinear comum", "Plain bilinear", "Bilineal com\xc3\xban", "Bilineare semplice", "Bilin\xc3\xa9""aire simple" },
	{ "Leves", "Light", "Leves", "Leggere", "L\xc3\xa9g\xc3\xa8res" },
	{ "M\xc3\xa9""dias", "Medium", "Medias", "Medie", "Moyennes" },
	{ "Fortes", "Strong", "Fuertes", "Forti", "Fortes" },
	{ "Continuar", "Resume", "Continuar", "Riprendi", "Reprendre" },
	{ "Escolher outro jogo", "Choose another game", "Elegir otro juego", "Scegli un altro gioco", "Choisir un autre jeu" },
	{ "Sair do jogo", "Quit the game", "Salir del juego", "Esci dal gioco", "Quitter le jeu" },
	{ "Op\xc3\xa7\xc3\xb5""es", "Options", "Opciones", "Opzioni", "Options" },
	{ "Y: Op\xc3\xa7\xc3\xb5""es", "Y: Options", "Y: Opciones", "Y: Opzioni", "Y: Options" },
	{ "Port feito por Matherzin, baseado no UltraCombo", "Port by Matherzin, based on UltraCombo", "Port hecho por Matherzin, basado en UltraCombo",
	  "Port di Matherzin, basato su UltraCombo", "Port par Matherzin, bas\xc3\xa9 sur UltraCombo" },
	{ "Direcional: escolher e mudar     B: voltar e guardar     X: tudo como vem de f\xc3\xa1""brica\n"
	  "Sangue, golpes finais, cr\xc3\xa9""ditos e demonstra\xc3\xa7\xc3\xa3o valem ao abrir o jogo. A dificuldade recome\xc3\xa7""a o jogo.",
	  "D-pad: choose and change     B: back and save     X: everything as it came from the factory\n"
	  "Blood, finishing moves, credits and demo sound apply when the game opens. Difficulty starts the game over.",
	  "Cruceta: elegir y cambiar     B: volver y guardar     X: todo como viene de f\xc3\xa1""brica\n"
	  "Sangre, golpes finales, cr\xc3\xa9""ditos y demostraci\xc3\xb3n valen al abrir el juego. La dificultad reinicia el juego.",
	  "Croce: scegli e cambia     B: indietro e salva     X: tutto come di fabbrica\n"
	  "Sangue, mosse finali, crediti e demo valgono all'avvio del gioco. La difficolt\xc3\xa0 riavvia il gioco.",
	  "Croix : choisir et changer     B : retour et sauvegarde     X : r\xc3\xa9glages d'usine\n"
	  "Sang, coups de gr\xc3\xa2""ce, cr\xc3\xa9""dits et d\xc3\xa9mo valent au lancement du jeu. La difficult\xc3\xa9 relance le jeu." },
	{ "Carregando...", "Loading...", "Cargando...", "Caricamento...", "Chargement..." },
	{ "Nova dificuldade: o jogo recome\xc3\xa7""a...", "New difficulty: the game starts over...", "Nueva dificultad: el juego vuelve a empezar...",
	  "Nuova difficolt\xc3\xa0: il gioco ricomincia...", "Nouvelle difficult\xc3\xa9 : le jeu recommence..." },
	{ "Killer Instinct no Xbox 360", "Killer Instinct on Xbox 360", "Killer Instinct en Xbox 360", "Killer Instinct su Xbox 360", "Killer Instinct sur Xbox 360" },
	{ "Back + Start: sair", "Back + Start: quit", "Back + Start: salir", "Back + Start: esci", "Back + Start : quitter" },
	{ "O disco do jogo nao pode ser lido. Veja o LEIA-ME.", "The game's disk can't be read. See the README.",
	  "No se puede leer el disco del juego. Mira el README.", "Impossibile leggere il disco del gioco. Vedi il README.",
	  "Impossible de lire le disque du jeu. Voir le README." },
	{ "Nenhum jogo encontrado nesta pasta.\n\n"
	  "Coloque aqui, dos seus proprios arquivos do MAME:\n"
	  "  kinst.zip  e  kinst\\kinst.chd   (Killer Instinct)\n"
	  "  kinst2.zip e  kinst2\\kinst2.chd (Killer Instinct 2)\n\n"
	  "Veja o LEIA-ME.  Back + Start: sair",
	  "No game found in this folder.\n\n"
	  "Put here, from your own MAME files:\n"
	  "  kinst.zip  and  kinst\\kinst.chd   (Killer Instinct)\n"
	  "  kinst2.zip and  kinst2\\kinst2.chd (Killer Instinct 2)\n\n"
	  "See the README.  Back + Start: quit",
	  "No hay ning\xc3\xban juego en esta carpeta.\n\n"
	  "Pon aqu\xc3\xad, de tus propios archivos de MAME:\n"
	  "  kinst.zip  y  kinst\\kinst.chd   (Killer Instinct)\n"
	  "  kinst2.zip y  kinst2\\kinst2.chd (Killer Instinct 2)\n\n"
	  "Mira el README.  Back + Start: salir",
	  "Nessun gioco in questa cartella.\n\n"
	  "Metti qui, dai tuoi file di MAME:\n"
	  "  kinst.zip  e  kinst\\kinst.chd   (Killer Instinct)\n"
	  "  kinst2.zip e  kinst2\\kinst2.chd (Killer Instinct 2)\n\n"
	  "Vedi il README.  Back + Start: esci",
	  "Aucun jeu dans ce dossier.\n\n"
	  "Mettez ici, depuis vos propres fichiers MAME :\n"
	  "  kinst.zip  et  kinst\\kinst.chd   (Killer Instinct)\n"
	  "  kinst2.zip et  kinst2\\kinst2.chd (Killer Instinct 2)\n\n"
	  "Voir le README.  Back + Start : quitter" },
};

static const char *T(const char *pt)
{
	const int l = opt[O_LANGUAGE];
	if (l <= LANG_PT || l >= LANGS) return pt;
	for (size_t i = 0; i < sizeof words / sizeof words[0]; i++)
		if (!strcmp(words[i][LANG_PT], pt)) return words[i][l];
	return pt;
}

// The console's own language at first, English for one the menu doesn't have.
static int console_language(void)
{
	switch (xsdk_system_language()) {
	case XSDK_LANGUAGE_PORTUGUESE: return LANG_PT;
	case XSDK_LANGUAGE_SPANISH: return LANG_ES;
	case XSDK_LANGUAGE_ITALIAN: return LANG_IT;
	case XSDK_LANGUAGE_FRENCH: return LANG_FR;
	default: return LANG_EN;
	}
}

static void options_defaults(void)
{
	const int language = opt[O_LANGUAGE];
	for (int i = 0; i < OPTIONS; i++) opt[i] = option_info[i].start;
	opt[O_LANGUAGE] = language;              // X resets the rest, not the language
}

static void options_load(void)
{
	opt[O_LANGUAGE] = console_language();
	options_defaults();
	FILE *f = fopen("game:\\ki_opcoes.cfg", "rb");
	if (!f) return;
	opt[O_LANGUAGE] = LANG_PT;               // saved before there was a choice: it was Portuguese
	char line[80], key[32];
	int v;
	bool mapped = false;
	while (fgets(line, sizeof line, f))
		if (sscanf(line, "%31[^=]=%d", key, &v) == 2)
			for (int i = 0; i < OPTIONS; i++)
				if (!strcmp(key, option_info[i].key) && v >= 0 && v < option_info[i].count) {
					opt[i] = v;
					if (i >= O_MAP_HQ) mapped = true;
				}
	fclose(f);
	if (!mapped) ki_layout_apply(opt[O_LAYOUT]);   // a file from before the buttons could be chosen one by one
}

static void options_save(void)
{
	if (flag_file("ki_nosave.txt", 0)) return;
	FILE *f = fopen("game:\\ki_opcoes.cfg", "wb");
	if (!f) { xsdk_log_write("ki360: ki_opcoes.cfg can't be written"); return; }
	for (int i = 0; i < OPTIONS; i++) fprintf(f, "%s=%d\n", option_info[i].key, opt[i]);
	fclose(f);
}

// ---- what ki360_menu.cpp sees of the options ----
// The three ready-made layouts, in O_MAP_HQ's order: punches on top and kicks below, from quick to fierce; the other way up; and
// the fierce punch on the left trigger.
static const uint8_t layouts[LAYOUTS][6] = {
	{ BTN_X, BTN_Y, BTN_RB, BTN_A, BTN_B, BTN_RT },
	{ BTN_A, BTN_B, BTN_RT, BTN_X, BTN_Y, BTN_RB },
	{ BTN_X, BTN_Y, BTN_LT, BTN_A, BTN_B, BTN_RT },
};
int ki_opt(int i) { return i >= 0 && i < OPTIONS ? opt[i] : 0; }
void ki_opt_put(int i, int v)
{
	if (i < 0 || i >= OPTIONS || v < 0 || v >= option_info[i].count) return;
	opt[i] = v;
	if (i >= O_MAP_HQ) opt[O_LAYOUT] = ki_layout_now() < LAYOUTS ? ki_layout_now() : opt[O_LAYOUT];
}
int ki_opt_count(int i) { return i >= 0 && i < OPTIONS ? option_info[i].count : 0; }
const char *ki_opt_label(int i) { return i >= 0 && i < OPTIONS ? T(option_info[i].label) : ""; }
const char *ki_opt_value(int i, int v) { return i >= 0 && i < OPTIONS && v >= 0 && v < option_info[i].count ? T(option_info[i].names[v]) : ""; }
void ki_opt_defaults(void) { options_defaults(); }
void ki_layout_apply(int layout)
{
	if (layout < 0 || layout >= LAYOUTS) return;
	for (int a = 0; a < 6; a++) opt[O_MAP_HQ + a] = layouts[layout][a];
	opt[O_LAYOUT] = layout;
}
int ki_layout_now(void)
{
	for (int l = 0; l < LAYOUTS; l++)
		if (!memcmp((const int[]){ layouts[l][0], layouts[l][1], layouts[l][2], layouts[l][3], layouts[l][4], layouts[l][5] }, &opt[O_MAP_HQ], 6 * sizeof(int)))
			return l;
	return LAYOUTS;
}

// The board's switches: bits 0-1 blood, 2 demo sounds, 3 finishing moves, 5 blood colour on KI1, 8-13 coinage, as UltraCombo sets them.
static uint32_t options_dsw(void)
{
	uint32_t d = 0xffffffffu;
	d = (d & ~3u) | (uint32_t)opt[O_BLOOD];
	if (!opt[O_DEMO_SOUND]) d &= ~0x04u;
	if (!opt[O_FINISHING]) d &= ~0x08u;
	if (!opt[O_COINS]) d = (d & ~0x3e00u) | 0x3000u;
	if (game.has_blood_colour && opt[O_BLOOD_COLOUR]) d &= ~0x20u;
	return d;
}

// ---- the player's files: loose, in a folder named after MAME's set, or in MAME's zip, found by CRC whatever their names ----
static uint32_t crc32_bytes(const uint8_t *p, size_t n)
{
	static uint32_t table[256];
	if (!table[1])
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;
			for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
			table[i] = c;
		}
	uint32_t c = ~0u;
	for (size_t i = 0; i < n; i++) c = table[(c ^ p[i]) & 0xff] ^ (c >> 8);
	return ~c;
}

static uint8_t *zip_data;
static size_t zip_bytes;
static mz_zip_archive zip;
static bool zip_open;

static void zip_close(void)
{
	if (zip_open) mz_zip_reader_end(&zip);
	free(zip_data);
	zip_data = NULL;
	zip_open = false;
}

static bool open_zip(const game_t *g)
{
	zip_close();
	char path[128];
	snprintf(path, sizeof path, "game:\\%s.zip", g->set);
	FILE *f = fopen(path, "rb");
	if (!f) return false;
	fseek(f, 0, SEEK_END);
	zip_bytes = (size_t)ftell(f);
	fseek(f, 0, SEEK_SET);
	zip_data = malloc(zip_bytes);
	if (!zip_data || fread(zip_data, 1, zip_bytes, f) != zip_bytes) { fclose(f); free(zip_data); zip_data = NULL; return false; }
	fclose(f);
	memset(&zip, 0, sizeof zip);
	zip_open = mz_zip_reader_init_mem(&zip, zip_data, zip_bytes, 0);
	if (!zip_open) { free(zip_data); zip_data = NULL; }
	return zip_open;
}

static bool load_loose(const game_t *g, const char *name, uint32_t crc, uint8_t *buf, size_t size)
{
	char path[160];
	snprintf(path, sizeof path, "game:\\%s\\%s", g->set, name);
	FILE *f = fopen(path, "rb");
	if (!f) {
		snprintf(path, sizeof path, "game:\\%s", name);
		f = fopen(path, "rb");
	}
	if (!f) return false;
	size_t n = fread(buf, 1, size, f);
	fclose(f);
	return n == size && (!crc || crc32_bytes(buf, size) == crc);
}

static bool load_by_crc(const game_t *g, const char *name, uint32_t crc, uint8_t *buf, size_t size)
{
	if (load_loose(g, name, crc, buf, size)) return true;
	if (!zip_open) return false;
	for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip); i++) {
		mz_zip_archive_file_stat st;
		if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_uncomp_size != size || st.m_crc32 != crc) continue;
		return mz_zip_reader_extract_to_mem(&zip, i, buf, size, 0);
	}
	return false;
}

// dcs.c's way to its ROMs.
bool ki_load_rom(const char *name, uint8_t *buf, size_t size)
{
	for (int i = 0; i < 8; i++)
		if (!strcmp(name, game.sound_roms[i])) return load_by_crc(&game, name, game.sound_crc[i], buf, size);
	return false;
}

static int found_version(const game_t *g, uint8_t *buf)
{
	for (int v = 0; v < 4 && g->versions[v].label; v++)
		if (load_by_crc(g, g->versions[v].rom, g->versions[v].crc, buf, ROM_SIZE)) return v;
	return -1;
}

static const char *find_disk(const game_t *g, char *path, size_t n)
{
	snprintf(path, n, "game:\\%s\\%s", g->set, g->disk);
	if (file_there(path)) return path;
	snprintf(path, n, "game:\\%s", g->disk);
	if (file_there(path)) return path;
	snprintf(path, n, "game:\\%s\\%s", g->set, g->chd);
	if (file_there(path)) return path;
	snprintf(path, n, "game:\\%s", g->chd);
	if (file_there(path)) return path;
	return NULL;
}

// ---- pads ----
enum {
	IN_HQ = 0x0001, IN_HM = 0x0002, IN_HF = 0x0004, IN_LQ = 0x0008, IN_LM = 0x0010, IN_LF = 0x0020,
	IN_UP = 0x0040, IN_DOWN = 0x0080, IN_LEFT = 0x0100, IN_RIGHT = 0x0200, IN_START = 0x0400, IN_COIN = 0x0800,
	IN_TEST = 0x1000,
};

static uint32_t pad_bits(uint32_t index, uint32_t *buttons_out)
{
	INPUT_STATE s;
	memset(&s, 0, sizeof s);
	if (XamInputGetState(index, 0, &s) != ERROR_SUCCESS) { *buttons_out = 0; return 0; }
	uint32_t b = s.gamepad.buttons, v = 0;
	*buttons_out = b;
	const int dead = 12000;
	if ((b & INPUT_GAMEPAD_DPAD_UP) || s.gamepad.thumb_ly > dead) v |= IN_UP;
	if ((b & INPUT_GAMEPAD_DPAD_DOWN) || s.gamepad.thumb_ly < -dead) v |= IN_DOWN;
	if ((b & INPUT_GAMEPAD_DPAD_LEFT) || s.gamepad.thumb_lx < -dead) v |= IN_LEFT;
	if ((b & INPUT_GAMEPAD_DPAD_RIGHT) || s.gamepad.thumb_lx > dead) v |= IN_RIGHT;
	// Each attack from the button chosen for it (Controles in the menu); one button may serve several.
	static const uint32_t attack[6] = { IN_HQ, IN_HM, IN_HF, IN_LQ, IN_LM, IN_LF };
	static const uint32_t face[BTN_LT] = { INPUT_GAMEPAD_A, INPUT_GAMEPAD_B, INPUT_GAMEPAD_X, INPUT_GAMEPAD_Y, INPUT_GAMEPAD_LEFT_SHOULDER,
		INPUT_GAMEPAD_RIGHT_SHOULDER };
	const bool lt = s.gamepad.left_trigger > 80, rt = s.gamepad.right_trigger > 80;
	for (int a = 0; a < 6; a++) {
		const int m = opt[O_MAP_HQ + a];
		if (m < BTN_LT ? (b & face[m]) != 0 : m == BTN_LT ? lt : m == BTN_RT && rt) v |= attack[a];
	}
	if (b & INPUT_GAMEPAD_START) v |= IN_START;
	if (b & INPUT_GAMEPAD_BACK) v |= IN_COIN;
	return v;
}

// ---- scripted input, for tests: the regression's "frame:button:duration,..." ----
typedef struct { const char *name; int port; uint32_t bit; } button_t;
static const button_t script_buttons[] = {
	{ "p1hq", 0, IN_HQ }, { "p1hm", 0, IN_HM }, { "p1hf", 0, IN_HF }, { "p1lq", 0, IN_LQ }, { "p1lm", 0, IN_LM }, { "p1lf", 0, IN_LF },
	{ "p1up", 0, IN_UP }, { "p1down", 0, IN_DOWN }, { "p1left", 0, IN_LEFT }, { "p1right", 0, IN_RIGHT }, { "start1", 0, IN_START },
	{ "coin1", 0, IN_COIN }, { "test", 0, IN_TEST },
	{ "p2hq", 1, IN_HQ }, { "p2hm", 1, IN_HM }, { "p2hf", 1, IN_HF }, { "p2lq", 1, IN_LQ }, { "p2lm", 1, IN_LM }, { "p2lf", 1, IN_LF },
	{ "p2up", 1, IN_UP }, { "p2down", 1, IN_DOWN }, { "p2left", 1, IN_LEFT }, { "p2right", 1, IN_RIGHT }, { "start2", 1, IN_START },
	{ "coin2", 1, IN_COIN },
};
typedef struct { int frame, len; const button_t *b; } script_ev_t;
static script_ev_t script[512];
static int nscript;
static bool scripted;

static void load_script(void)
{
	FILE *f = fopen("game:\\ki_script.txt", "rb");
	if (!f) return;
	static char text[16384];
	size_t n = fread(text, 1, sizeof text - 1, f);
	fclose(f);
	text[n] = 0;
	scripted = true;
	for (char *t = strtok(text, ",\r\n "); t && nscript < 512; t = strtok(NULL, ",\r\n ")) {
		int frame, len;
		char name[16];
		if (sscanf(t, "%d:%15[^:]:%d", &frame, name, &len) != 3) continue;
		for (size_t i = 0; i < sizeof script_buttons / sizeof script_buttons[0]; i++)
			if (!strcmp(name, script_buttons[i].name)) script[nscript++] = (script_ev_t){ frame, len, &script_buttons[i] };
	}
	xsdk_log_write("ki360: script with %d events", nscript);
}

static void apply_script(int frame)
{
	uint32_t v[2] = { 0, 0 };
	for (int i = 0; i < nscript; i++)
		if (frame >= script[i].frame && frame < script[i].frame + script[i].len) v[script[i].b->port] |= script[i].b->bit;
	hw.p1 = ~v[0];
	hw.p2 = ~v[1];
}

// ---- sound: DCS's output through a ring to a thread feeding the kernel at 48 kHz ----
#define AUDIO_RING 32768u
static int16_t audio_ring[AUDIO_RING];
static volatile uint32_t audio_w, audio_r;
static volatile float audio_rate = 31250.0f;
static volatile bool audio_stop;
static uint32_t audio_underruns;
static volatile float audio_gain = 1.0f;

static uint32_t audio_thread(void *unused)
{
	(void)unused;
	double pos = 0.0;
	float last = 0.0f, next = 0.0f;
	const uint32_t target = 1536;
	for (;;) {
		float *frame;
		NTSTATUS st = xsdk_audio_next_frame(1000, &frame);
		if (audio_stop) return 0;
		if (st == (NTSTATUS)0xC00000B5L) continue;
		if (!NT_SUCCESS(st)) {
			xsdk_log_write("ki360: audio output stopped: 0x%08X", (unsigned)st);
			return 1;
		}
		memset(frame, 0, XSDK_AUDIO_FRAME_FLOATS * sizeof(float));
		uint32_t fill = audio_w - audio_r;
		// Keeps the ring near its target by nudging the rate: the screen's 60 Hz isn't the arcade's 58.96.
		double adj = 1.0 + ((double)fill - (double)target) / (double)target * 0.02;
		if (adj < 0.97) adj = 0.97;
		if (adj > 1.03) adj = 1.03;
		const double step = (double)audio_rate / XSDK_AUDIO_RATE_HZ * adj;
		for (int i = 0; i < XSDK_AUDIO_FRAME_SAMPLES; i++) {
			pos += step;
			while (pos >= 1.0) {
				pos -= 1.0;
				last = next;
				if (audio_w != audio_r) {
					next = audio_ring[audio_r % AUDIO_RING] / 32768.0f;
					__asm__ volatile("lwsync");
					audio_r = audio_r + 1;
				} else audio_underruns++;
			}
			float s = (last + (next - last) * (float)pos) * audio_gain;
			// Above 100% the loud peaks would clip: past 0.75 they bend smoothly towards 1 instead.
			const float m = s < 0.0f ? -s : s;
			if (m > 0.75f) {
				const float over = (m - 0.75f) / 0.25f;
				const float bent = 0.75f + 0.25f * over / (1.0f + over);
				s = s < 0.0f ? -bent : bent;
			}
			frame[XSDK_AUDIO_FRONT_LEFT * XSDK_AUDIO_FRAME_SAMPLES + i] = s;
			frame[XSDK_AUDIO_FRONT_RIGHT * XSDK_AUDIO_FRAME_SAMPLES + i] = s;
		}
		xsdk_audio_queue_frame();
	}
}

static double sound_energy;              // the board's output in the log's window: its level (RMS) and samples
static uint32_t sound_samples;

static void feed_audio(bool discard)
{
	static int16_t tmp[8192];
	audio_rate = (float)sound_rate_now();
	int n = sound_fetch(tmp, 8192);
	for (int i = 0; i < n; i++) { const double v = tmp[i]; sound_energy += v * v; }
	sound_samples += (uint32_t)n;
	if (discard) return;
	for (int i = 0; i < n; i++) {
		if (audio_w - audio_r >= AUDIO_RING) break;
		audio_ring[audio_w % AUDIO_RING] = tmp[i];
		__asm__ volatile("lwsync");
		audio_w = audio_w + 1;
	}
}

// ---- the picture ----
enum { SCREEN_TEXTURES = 3 };
static XsdkTexture screen_tex[SCREEN_TEXTURES];
static XsdkSamplerState sampler_near, sampler_soft;
static XsdkShader vs, ps, ps_sharp, ps_cubic, ps_scale3x;
static volatile uint32_t *quad;
static uint32_t present_w, present_h;
static bool have_screen, wide;
// The picture's filter.
enum { FILTER_SHARP, FILTER_NEAREST, FILTER_SOFT, FILTER_CUBIC, FILTER_SCALE3X, FILTERS };
static int filter;
static char fps_text[9] = "FPS --";
static XsdkTexture offscreen;
static bool have_offscreen;
static XsdkTexture *last_tex;
enum { QUAD_FLOATS = 4, QUAD_VERTS = 4 };

static const XsdkVertexElement quad_layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 8 },
};

static bool video_open(void)
{
	NTSTATUS st = xsdk_gpu_open();
	if (!NT_SUCCESS(st)) { xsdk_log_write("ki360: xsdk_gpu_open failed: 0x%08X", (unsigned)st); return false; }
	st = xsdk_present_open(XSDK_DISPLAY_720P, 3, 1, &present_w, &present_h);
	const bool display = NT_SUCCESS(st);
	if (!display) {
		xsdk_log_write("ki360: no display (0x%08X): Xenia, drawing into a texture instead", (unsigned)st);
		present_w = 1280;
		present_h = 720;
		st = xsdk_texture_create(&offscreen, XSDK_FORMAT_A8R8G8B8, present_w, present_h, 1, true);
		if (!NT_SUCCESS(st)) return false;
		xsdk_texture_base_at_corner(&offscreen);
		have_offscreen = true;
	}
	st = xsdk_shader_load(&vs, blit_vert.container, blit_vert.container_bytes);
	if (NT_SUCCESS(st)) st = xsdk_shader_load(&ps, blit_frag.container, blit_frag.container_bytes);
	if (NT_SUCCESS(st)) st = xsdk_shader_load(&ps_sharp, blit_sharp_frag.container, blit_sharp_frag.container_bytes);
	if (NT_SUCCESS(st)) st = xsdk_shader_load(&ps_cubic, blit_cubic_frag.container, blit_cubic_frag.container_bytes);
	if (NT_SUCCESS(st)) st = xsdk_shader_load(&ps_scale3x, blit_scale3x_frag.container, blit_scale3x_frag.container_bytes);
	if (NT_SUCCESS(st))
		st = xsdk_shader_set_vertex_layout(&vs, quad_layout, 2, (const uint32_t[]){ QUAD_FLOATS * 4 });
	if (!NT_SUCCESS(st)) { xsdk_log_write("ki360: shaders failed: 0x%08X", (unsigned)st); return false; }
	for (int i = 0; i < SCREEN_TEXTURES; i++) {
		st = xsdk_texture_create(&screen_tex[i], XSDK_FORMAT_A1R5G5B5, 320, 240, 1, false);
		if (!NT_SUCCESS(st)) { xsdk_log_write("ki360: texture failed: 0x%08X", (unsigned)st); return false; }
		// The game's words have blue at the top: blue and red swapped, alpha always 1.
		const uint32_t channels[4] = { XSDK_CHANNEL_BLUE, XSDK_CHANNEL_GREEN, XSDK_CHANNEL_RED, XSDK_CHANNEL_ONE };
		xsdk_texture_swizzle(&screen_tex[i], channels);
	}
	XsdkSampler s = { .mag_filter = XSDK_FILTER_POINT, .min_filter = XSDK_FILTER_POINT, .mip_filter = XSDK_FILTER_POINT,
		.address_u = XSDK_ADDRESS_CLAMP, .address_v = XSDK_ADDRESS_CLAMP };
	xsdk_texture_sampler_state(&sampler_near, &s);
	s.mag_filter = s.min_filter = XSDK_FILTER_LINEAR;
	xsdk_texture_sampler_state(&sampler_soft, &s);
	quad = xsdk_gpu_alloc(2 * QUAD_FLOATS * QUAD_VERTS * 4);
	if (!quad) return false;
	// 320x240 three times over is 960x720: whole pixels, centred, black at the sides.
	const float x = 960.0f / (float)present_w;
	// The second: the whole screen, stretched to 16:9.
	const float verts[2 * QUAD_VERTS][QUAD_FLOATS] = {
		{ -x, 1.0f, 0.0f, 0.0f }, { x, 1.0f, 1.0f, 0.0f }, { -x, -1.0f, 0.0f, 1.0f }, { x, -1.0f, 1.0f, 1.0f },
		{ -1.0f, 1.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f, 0.0f }, { -1.0f, -1.0f, 0.0f, 1.0f }, { 1.0f, -1.0f, 1.0f, 1.0f },
	};
	uint32_t words[2 * QUAD_FLOATS * QUAD_VERTS];
	memcpy(words, verts, sizeof verts);
	for (int i = 0; i < 2 * QUAD_FLOATS * QUAD_VERTS; i++) quad[i] = words[i];
	xsdk_gpu_invalidate(xsdk_gpu_address(quad), 2 * QUAD_FLOATS * QUAD_VERTS * 4);
	st = xsdk_text_open();
	if (!NT_SUCCESS(st)) xsdk_log_write("ki360: text failed: 0x%08X", (unsigned)st);
	have_screen = true;
	return display;
}

// BGR555 words in the guest's byte order, in RAM, straight into the texture in the CPU's order, two at a time: write-combined
// memory takes 32-bit stores far faster than a copy.
// The arcade fills the framebuffer with a solid primary colour during POST.
static bool boot_test_pattern(void)
{
	const uint16_t *pixels = video_base();
	unsigned black = 0, blue = 0, red = 0, samples = 0;
	for (int y = 24; y < 224; y += 16) {
		for (int x = 24; x < 304; x += 16) {
			const uint16_t pixel = le16(pixels[y * 320 + x]) & 0x7fff;
			black += pixel == 0;
			blue += pixel == 0x7c00;
			red += pixel == 0x001f;
			samples++;
		}
	}
	// The fill advances by rows. Untouched rows are still black.
	return (blue && black + blue >= samples - 4)
		|| (red && black + red >= samples - 4);
}

static void convert_frame(XsdkTexture *tex, bool blank)
{
	const uint32_t *src = (const uint32_t *)video_base();
	for (int y = 0; y < 240; y++) {
		volatile uint32_t *dst = tex->texels + (uint32_t)y * tex->pitch / 2;
		for (int x = 0; x < 160; x++) {
			if (!blank && !(x & 7)) __builtin_prefetch(src + x + 32);
			const uint32_t w = blank ? 0 : src[x];
			dst[x] = (w & 0x00ff00ffu) << 8 | (w >> 8 & 0x00ff00ffu);
		}
		src += 160;
	}
	__asm__ volatile("sync");
}

static void draw_text_frame(const char *text, uint32_t argb, int x, int y, uint32_t scale)
{
	if (have_screen) xsdk_text_draw(x, y, scale, argb, text);
}

static void draw_fps_counter(void)
{
	const int x = (int)present_w - 20 - 10 * XSDK_TEXT_CELL_WIDTH;
	const int y = 10;
	const uint32_t orange = 0xffff9c32;
	xsdk_text_draw(x, y, 1, orange,
		"┌────────┐\n"
		"│        │\n"
		"└────────┘");
	xsdk_text_draw(x + XSDK_TEXT_CELL_WIDTH, y + XSDK_TEXT_CELL_HEIGHT, 1, orange, fps_text);
}

static void show_frame(uint32_t frame, const char *osd, uint64_t *upload_ticks, bool blank)
{
	uint32_t address = offscreen.address;
	if (!have_offscreen) {
		NTSTATUS st = xsdk_present_begin(&address, 5000);
		if (!NT_SUCCESS(st)) { xsdk_log_write("ki360: present failed: 0x%08X", (unsigned)st); return; }
	}
	const uint64_t t0 = ticks();
	XsdkTexture *tex = &screen_tex[frame % SCREEN_TEXTURES];
	last_tex = tex;
	// One draw a frame reads the last one's: this texture is two frames old, so no wait, whose sleep cost 2 ms a frame on the
	// console. Xenia has no present to pace it.
	if (have_offscreen) xsdk_gpu_wait(xsdk_gpu_fence(), 100);
	convert_frame(tex, blank);
	xsdk_gpu_invalidate(tex->address, tex->size_bytes);
	*upload_ticks += ticks() - t0;
	xsdk_gpu_set_target(present_w, present_h);
	// The lines and the mask, in the shader. Each game line is 3 rows at 720; the curve darkens half a line on average,
	// where the old single dark row darkened a third, hence two thirds of the old strengths.
	static const float line_dark[5] = { 0.0f, 0.11f, 0.22f, 0.35f, 0.18f };
	const float look[4] = { line_dark[opt[O_LINES]], opt[O_LINES] == 4 ? 0.25f : 0.0f, wide ? 1280.0f / 3.0f : 320.0f, 0.0f };
	const XsdkShader *pixel = &ps;
	const XsdkBuiltShader *built = &blit_frag;
	int push = BLIT_FRAG_PUSH, sampler = BLIT_FRAG_SAMPLER_0_0;
	if (filter == FILTER_SHARP) { pixel = &ps_sharp; built = &blit_sharp_frag; push = BLIT_SHARP_FRAG_PUSH; sampler = BLIT_SHARP_FRAG_SAMPLER_0_0; }
	if (filter == FILTER_CUBIC) { pixel = &ps_cubic; built = &blit_cubic_frag; push = BLIT_CUBIC_FRAG_PUSH; sampler = BLIT_CUBIC_FRAG_SAMPLER_0_0; }
	if (filter == FILTER_SCALE3X) { pixel = &ps_scale3x; built = &blit_scale3x_frag; push = BLIT_SCALE3X_FRAG_PUSH; sampler = BLIT_SCALE3X_FRAG_SAMPLER_0_0; }
	xsdk_gpu_set_shaders(&vs, pixel);
	xsdk_built_shader_set_literals(&blit_vert);
	xsdk_built_shader_set_literals(built);
	xsdk_gpu_set_pixel_constants((uint32_t)push, look, 1);
	xsdk_gpu_set_vertices(0, xsdk_gpu_address(quad) + (wide ? QUAD_FLOATS * QUAD_VERTS * 4 : 0), QUAD_FLOATS * QUAD_VERTS * 4);
	xsdk_gpu_set_texture(sampler, tex, filter == FILTER_NEAREST || filter == FILTER_SCALE3X ? &sampler_near : &sampler_soft);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, QUAD_VERTS);
	if (!blank && osd && *osd) draw_text_frame(osd, 0xffffff00, 170, 40, 1);
	if (!blank && opt[O_FPS]) draw_fps_counter();
	xsdk_gpu_resolve(address, present_w, present_h, 0xff000000);
	if (!have_offscreen) xsdk_present_end();
}

static void show_message(const char *text)
{
	if (!have_screen) return;
	uint32_t address = offscreen.address;
	if (!have_offscreen && !NT_SUCCESS(xsdk_present_begin(&address, 5000))) return;
	xsdk_gpu_set_target(present_w, present_h);
	xsdk_text_draw(100, 80, 2, 0xffffffff, text);
	xsdk_gpu_resolve(address, present_w, present_h, 0xff101018);
	if (!have_offscreen) xsdk_present_end();
}

// ---- the machine ----
static int sound_acc, slice_cycles = 256;
uint64_t dsp_ticks;

static void run_frame(void)
{
	for (int line = 0; line < LINES; line++) {
		if (line == VISIBLE_LINES) cpu_set_irq(0, true);
		if (line == 0) cpu_set_irq(0, false);
		int remaining = CYCLES_PER_LINE;
		while (remaining > 0) {
			int slice = remaining < slice_cycles ? remaining : slice_cycles;
			int ran = (int)cpu_run((uint64_t)slice);
			if (cpu_idle) {
				if (ran < remaining) cpu_skip((uint64_t)(remaining - ran));
				slice = remaining;
			}
			ide_tick(slice);
			sound_acc += slice;
			sound_run(sound_acc / 10);
			sound_acc %= 10;
			remaining -= slice;
		}
	}
}

// PPM of the guest's frame, for tests without a display.
static void dump_frame(int frame)
{
	char path[64];
	snprintf(path, sizeof path, "cache:\\ki_frame_%d.ppm", frame);
	FILE *f = fopen(path, "wb");
	if (!f) return;
	fprintf(f, "P6\n320 240\n255\n");
	const uint16_t *src = video_base();
	static uint8_t row[960];
	for (int y = 0; y < 240; y++) {
		for (int x = 0; x < 320; x++) {
			uint32_t p = le16(src[y * 320 + x]);
			row[x * 3] = (uint8_t)((p & 31) << 3);
			row[x * 3 + 1] = (uint8_t)(((p >> 5) & 31) << 3);
			row[x * 3 + 2] = (uint8_t)(((p >> 10) & 31) << 3);
		}
		fwrite(row, 1, 960, f);
	}
	fclose(f);
}

// What the GPU drew, for tests without a display.
static void dump_gpu_frame(int frame)
{
	xsdk_gpu_wait(xsdk_gpu_fence(), 2000);
	char path[64];
	snprintf(path, sizeof path, "cache:\\ki_gpu_%d.ppm", frame);
	FILE *f = fopen(path, "wb");
	if (!f) return;
	fprintf(f, "P6\n%u %u\n255\n", (unsigned)present_w, (unsigned)present_h);
	static uint32_t row[1280];
	static uint8_t out[1280 * 3];
	for (uint32_t y = 0; y < present_h; y++) {
		xsdk_texture_download_rows(&offscreen, 0, y, 1, row, sizeof row);
		for (uint32_t x = 0; x < present_w; x++) {
			const uint32_t p = __builtin_bswap32(row[x]);
			out[x * 3] = (uint8_t)(p >> 16);
			out[x * 3 + 1] = (uint8_t)(p >> 8);
			out[x * 3 + 2] = (uint8_t)p;
		}
		fwrite(out, 1, present_w * 3, f);
	}
	fclose(f);
}

// ---- choosing a game ----
// The picture menu: ki_menu.bin beside the .xex, 1280x720 of RGB bytes, from tools/make_menu.py, the player's own and never in the
// .xex. Without it, the menu in text. One texture for each choice, the chosen cabinet brighter, the other darker.
enum { MENU_W = 1280, MENU_H = 720, MENU_EDGE = 24, MENU_BRIGHT = 290, MENU_DIM = 80 };
static const struct { int x0, x1, y0, y1; } menu_cabinet[2] = { { 150, 600, 95, 680 }, { 705, 1125, 95, 680 } };

// How far inside a span, from 0 at its edge to 256 past MENU_EDGE.
static int menu_ramp(int at, int from, int to)
{
	int d = at - from < to - at ? at - from : to - at;
	if (d <= 0) return 0;
	return d >= MENU_EDGE ? 256 : d * 256 / MENU_EDGE;
}

static void menu_fill(XsdkTexture *tex, const uint8_t *rgb, int chosen)
{
	const int other = 1 - chosen;
	for (int y = 0; y < MENU_H; y++) {
		volatile uint32_t *dst = tex->texels + (uint32_t)y * tex->pitch;
		if (chosen < 0) {     // behind the options, all of it dark
			for (int x = 0; x < MENU_W; x++, rgb += 3)
				dst[x] = 0xff000000u | (uint32_t)(rgb[0] * 56 >> 8) << 16 | (uint32_t)(rgb[1] * 56 >> 8) << 8 | (uint32_t)(rgb[2] * 56 >> 8);
			continue;
		}
		const int ry_c = menu_ramp(y, menu_cabinet[chosen].y0, menu_cabinet[chosen].y1);
		const int ry_o = menu_ramp(y, menu_cabinet[other].y0, menu_cabinet[other].y1);
		for (int x = 0; x < MENU_W; x++, rgb += 3) {
			const int c = menu_ramp(x, menu_cabinet[chosen].x0, menu_cabinet[chosen].x1) * ry_c >> 8;
			const int o = menu_ramp(x, menu_cabinet[other].x0, menu_cabinet[other].x1) * ry_o >> 8;
			const int k = 256 + ((MENU_BRIGHT - 256) * c >> 8) + ((MENU_DIM - 256) * o >> 8);
			int r = rgb[0] * k >> 8, g = rgb[1] * k >> 8, b = rgb[2] * k >> 8;
			if (r > 255) r = 255;
			if (g > 255) g = 255;
			if (b > 255) b = 255;
			dst[x] = 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
		}
	}
	__asm__ volatile("sync");
	xsdk_gpu_invalidate(tex->address, tex->size_bytes);
}

static bool menu_begin(XsdkTexture *tex, uint32_t *address)
{
	*address = offscreen.address;
	if (!have_offscreen && !NT_SUCCESS(xsdk_present_begin(address, 5000))) return false;
	xsdk_gpu_set_target(present_w, present_h);
	if (!tex) return true;
	xsdk_gpu_set_shaders(&vs, &ps);
	xsdk_built_shader_set_literals(&blit_vert);
	xsdk_built_shader_set_literals(&blit_frag);
	const float no_look[4] = { 0.0f, 0.0f, 320.0f, 0.0f };
	xsdk_gpu_set_pixel_constants(BLIT_FRAG_PUSH, no_look, 1);
	// The game's own frame behind the menu keeps the shape chosen for it (4:3 or 16:9); the choice's picture fills the screen.
	const bool game_frame = tex == last_tex && !wide;
	xsdk_gpu_set_vertices(0, xsdk_gpu_address(quad) + (game_frame ? 0 : QUAD_FLOATS * QUAD_VERTS * 4), QUAD_FLOATS * QUAD_VERTS * 4);
	xsdk_gpu_set_texture(BLIT_FRAG_SAMPLER_0_0, tex, &sampler_near);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, QUAD_VERTS);
	return true;
}

static void menu_end(uint32_t address)
{
	xsdk_gpu_resolve(address, present_w, present_h, 0xff101018);
	if (!have_offscreen) xsdk_present_end();
}

static void menu_draw(XsdkTexture *tex)
{
	uint32_t address;
	if (!menu_begin(tex, &address)) return;
	xsdk_text_draw(390, 8, 1, 0xffffffff, T("Port feito por Matherzin, baseado no UltraCombo"));
	xsdk_text_draw(565, 676, 2, 0xffffffff, T("Y: Op\xc3\xa7\xc3\xb5""es"));
	menu_end(address);
}

// The menu's pad; for tests, ki_menukeys.txt presses a key a frame instead, with a frame's release between: U D L R A B X Y S (Start),
// l r (shoulders), . (nothing).
static char menu_keys[128];
static int menu_key_at;
static bool menu_keys_on, menu_key_gap;
static int menu_test;

static void menu_input_open(void)
{
	menu_test = flag_file("ki_menutest.txt", 0);
	FILE *f = fopen("game:\\ki_menukeys.txt", "rb");
	if (!f) return;
	menu_keys_on = fgets(menu_keys, sizeof menu_keys, f) != NULL;
	fclose(f);
}

static bool menu_keys_done(void)
{
	return !menu_keys_on || !menu_keys[menu_key_at] || menu_keys[menu_key_at] == '\r' || menu_keys[menu_key_at] == '\n';
}

static uint32_t menu_read(uint32_t *b)
{
	if (!menu_keys_on) return pad_bits(0, b);
	*b = 0;
	menu_key_gap = !menu_key_gap;
	if (!menu_key_gap || menu_keys_done()) return 0;
	switch (menu_keys[menu_key_at++]) {
	case 'U': return IN_UP;
	case 'D': return IN_DOWN;
	case 'L': return IN_LEFT;
	case 'R': return IN_RIGHT;
	case 'A': *b = INPUT_GAMEPAD_A; break;
	case 'B': *b = INPUT_GAMEPAD_B; break;
	case 'X': *b = INPUT_GAMEPAD_X; break;
	case 'Y': *b = INPUT_GAMEPAD_Y; break;
	case 'S': *b = INPUT_GAMEPAD_START; break;
	case 'l': *b = INPUT_GAMEPAD_LEFT_SHOULDER; break;     // l r: the shoulders; '.': nothing, a frame for the menu to settle
	case 'r': *b = INPUT_GAMEPAD_RIGHT_SHOULDER; break;
	}
	return 0;
}

// The options' menu (ki360_menu.cpp), over the picture behind: the choice's picture, or the game's last frame.
static int options_screen(XsdkTexture *back, bool in_game)
{
	ki_ui_open(in_game);
	for (;;) {
		uint32_t b = 0;
		const uint32_t v = menu_read(&b);
		uint32_t address;
		int r = -1;
		if (menu_begin(back, &address)) {
			r = ki_ui_frame(v, b);
			menu_end(address);
		}
		if (menu_test && menu_keys_done()) {
			dump_gpu_frame(10 + menu_test);
			r = PAUSE_RESUME;
		}
		if (r >= 0) {
			options_save();
			return r;
		}
	}
}

// 0 or 1, the game chosen; -1 to leave; -2 if there's no picture to show.
static int menu_picture(const bool have[2])
{
	FILE *f = fopen("game:\\ki_menu.bin", "rb");
	if (!f) return -2;
	const size_t bytes = MENU_W * MENU_H * 3;
	uint8_t *rgb = malloc(bytes);
	const bool read_ok = rgb && fread(rgb, 1, bytes, f) == bytes;
	fclose(f);
	static XsdkTexture tex[3];
	if (!read_ok || !NT_SUCCESS(xsdk_texture_create(&tex[0], XSDK_FORMAT_A8R8G8B8, MENU_W, MENU_H, 1, false)) ||
		!NT_SUCCESS(xsdk_texture_create(&tex[1], XSDK_FORMAT_A8R8G8B8, MENU_W, MENU_H, 1, false)) ||
		!NT_SUCCESS(xsdk_texture_create(&tex[2], XSDK_FORMAT_A8R8G8B8, MENU_W, MENU_H, 1, false))) {
		xsdk_log_write("ki360: ki_menu.bin can't be used: it must be %u bytes", (unsigned)bytes);
		free(rgb);
		return -2;
	}
	menu_fill(&tex[0], rgb, 0);
	menu_fill(&tex[1], rgb, 1);
	menu_fill(&tex[2], rgb, -1);
	free(rgb);
	const int test = menu_test;
	int chosen = test == 2 || !have[0] ? 1 : 0, result = -3;
	bool released = menu_keys_on;
	uint32_t last_v = 0, last_b = 0;
	while (result == -3) {
		menu_draw(&tex[chosen]);
		if (test && menu_keys_done()) {
			dump_gpu_frame(test);
			result = -1;
			break;
		}
		uint32_t b = 0;
		const uint32_t v = menu_read(&b);
		if (!b && !v) released = true;
		if (released) {
			if ((v & IN_LEFT) && !(last_v & IN_LEFT) && have[0]) chosen = 0;
			if ((v & IN_RIGHT) && !(last_v & IN_RIGHT) && have[1]) chosen = 1;
			if ((b & INPUT_GAMEPAD_Y) && !(last_b & INPUT_GAMEPAD_Y)) {
				options_screen(&tex[2], false);
				released = false;
				if (test && menu_keys_done()) { result = -1; break; }
			}
			else if ((b & INPUT_GAMEPAD_BACK) && (b & INPUT_GAMEPAD_START)) result = -1;
			else if ((b & INPUT_GAMEPAD_A) && !(last_b & INPUT_GAMEPAD_A)) result = chosen;
			else if ((b & INPUT_GAMEPAD_START) && !(last_b & INPUT_GAMEPAD_START)) result = chosen;
			else if ((b & INPUT_GAMEPAD_B) && !(last_b & INPUT_GAMEPAD_B)) result = -1;
		}
		last_v = v;
		last_b = b;
	}
	xsdk_gpu_wait(xsdk_gpu_fence(), 1000);
	xsdk_texture_free(&tex[0]);
	xsdk_texture_free(&tex[1]);
	xsdk_texture_free(&tex[2]);
	return result;
}

static const game_t *choose_game(bool have[2])
{
	int forced = flag_file("ki_game.txt", 0);
	char again = 0;                          // reopened by itself to start a game over: straight back into it
	if (xsdk_launch_data(&again, 1) == 1 && (again == '1' || again == '2')) forced = again - '0';
	if (forced == 1 && have[0]) return &game_ki1;
	if (forced == 2 && have[1]) return &game_ki2;
	if (!have_screen) return have[1] ? &game_ki2 : &game_ki1;
	const int picked = menu_picture(have);
	if (picked == 0) return &game_ki1;
	if (picked == 1) return &game_ki2;
	if (picked == -1) return NULL;
	bool released = false;
	for (;;) {
		char text[256];
		snprintf(text, sizeof text, "%s\n%s\n\n%s%sY  %s\n\n%s", T("Killer Instinct no Xbox 360"),
			T("Port feito por Matherzin, baseado no UltraCombo"), have[0] ? "A  Killer Instinct\n" : "", have[1] ? "X  Killer Instinct 2\n" : "",
			T("Op\xc3\xa7\xc3\xb5""es"), T("Back + Start: sair"));
		show_message(text);
		uint32_t b = 0;
		menu_read(&b);
		if (!b) released = true;
		if (!released) continue;
		if ((b & INPUT_GAMEPAD_A) && have[0]) return &game_ki1;
		if ((b & INPUT_GAMEPAD_X) && have[1]) return &game_ki2;
		if (b & INPUT_GAMEPAD_Y) { options_screen(NULL, false); released = false; continue; }
		if ((b & INPUT_GAMEPAD_BACK) && (b & INPUT_GAMEPAD_START)) return NULL;
	}
}

static uint8_t rom_buf[ROM_SIZE];

// Treino and the rumble: where the game keeps its health and its clock, from UltraCombo's game profiles. The RAM keeps the guest's bytes.
#define TRAINING_REFILL_FRAMES 45
static void training_apply(void)
{
	static struct { uint8_t last; int still; } hp[2];
	if (!game.health_p1) return;
	if (ram2[game.timer_ones] <= 9 && ram2[game.timer_tens] <= 9 && ram2[game.timer_tick] < 0x50) ram2[game.timer_tick] = 0x40;
	for (int p = 0; p < 2; p++) {
		uint8_t *h = &ram2[game.health_p1 + (uint32_t)p * game.health_step];
		if (*h > game.health_max) continue;
		if (*h == hp[p].last) hp[p].still++;
		else { hp[p].last = *h; hp[p].still = 0; }
		if (*h && *h < game.health_max && hp[p].still >= TRAINING_REFILL_FRAMES) {
			*h = (uint8_t)game.health_max;
			hp[p].last = *h;
		}
	}
}

static int health_now(int p)
{
	if (!game.health_p1) return -1;
	const uint8_t h = ram2[game.health_p1 + (uint32_t)p * game.health_step];
	return ram2[game.timer_ones] <= 9 && ram2[game.timer_tens] <= 9 && h <= game.health_max ? h : -1;
}

static void rumble_update(void)
{
	static int last[2] = { -1, -1 }, left[2];
	for (int p = 0; p < 2; p++) {
		const int h = health_now(p), prev = last[p];
		last[p] = h;
		INPUT_VIBRATION vib = { 0, 0 };
		if (h >= 0 && prev >= 0 && h < prev) {
			const int d = prev - h > 40 ? 40 : prev - h;
			left[p] = 6 + d / 3;
			vib.left_motor_speed = (uint16_t)(0x5000 + d * 0x2a0);
			vib.right_motor_speed = vib.left_motor_speed / 2;
			XamInputSetState((uint32_t)p, 0, &vib);
		} else if (left[p] && --left[p] == 0) XamInputSetState((uint32_t)p, 0, &vib);
	}
}

// The disk's reading and unpacking on a core of its own.
static volatile bool ide_stop;
static uint32_t ide_thread(void *unused)
{
	(void)unused;
	ide_thread_run(&ide_stop);
	return 0;
}

// The game's settings (high scores, the operator's choices) written on a thread of their own: the copy is taken on the game's,
// the hard disk's wait (up to a third of a second on the console) is this one's.
static volatile bool save_stop, save_busy;
static volatile uint32_t save_asked;
static uint32_t save_thread(void *unused)
{
	(void)unused;
	uint32_t done = 0;
	while (!save_stop) {
		if (save_asked != done) {
			done = save_asked;
			save_busy = true;
			ide_flush_write();
			save_busy = false;
		} else xsdk_thread_sleep(50);
	}
	return 0;
}

// The sound board on a core of its own.
static volatile bool dsp_stop;
static uint32_t dsp_thread(void *unused)
{
	(void)unused;
	sound_thread_run(&dsp_stop);
	return 0;
}

int main(void)
{
	xsdk_log_write("ki360: Killer Instinct no Xbox 360. Port feito por Matherzin, baseado no UltraCombo (MIT)");
	xsdk_thread_move(2);
	bool screen = video_open();
	options_load();

	// What's there?
	bool have[2] = { false, false };
	const game_t *const games[2] = { &game_ki1, &game_ki2 };
	static char disk[2][128];
	static int version[2] = { -1, -1 };
	for (int i = 0; i < 2; i++) {
		open_zip(games[i]);
		version[i] = found_version(games[i], rom_buf);
		const char *d = find_disk(games[i], disk[i], sizeof disk[i]);
		have[i] = version[i] >= 0 && d;
		xsdk_log_write("ki360: %s: boot ROM %s, disk %s", games[i]->title, version[i] >= 0 ? games[i]->versions[version[i]].label : "not found", d ? d : "not found");
	}
	if (!have[0] && !have[1]) {
		xsdk_log_write("ki360: no game found");
		for (;;) {
			show_message(T("Nenhum jogo encontrado nesta pasta.\n\n"
				"Coloque aqui, dos seus proprios arquivos do MAME:\n"
				"  kinst.zip  e  kinst\\kinst.chd   (Killer Instinct)\n"
				"  kinst2.zip e  kinst2\\kinst2.chd (Killer Instinct 2)\n\n"
				"Veja o LEIA-ME.  Back + Start: sair"));
			uint32_t b = 0;
			pad_bits(0, &b);
			if (!screen || ((b & INPUT_GAMEPAD_BACK) && (b & INPUT_GAMEPAD_START))) return 1;
		}
	}
	menu_input_open();
	const game_t *g = choose_game(have);
	if (!g) return 0;
	const int gi = g == &game_ki1 ? 0 : 1;
	game_select(g);
	open_zip(g);
	if (found_version(g, rom_buf) < 0) return 1;
	memcpy(rom, rom_buf, ROM_SIZE);
	const bool nosave = flag_file("ki_nosave.txt", 0) != 0;
	static char settings[64];
	snprintf(settings, sizeof settings, "game:\\%s.settings", g->id);
	xsdk_log_write("ki360: %s, version %s, disk %s", g->title, g->versions[version[gi]].label, disk[gi]);
	if (!ide_open(disk[gi], nosave ? NULL : settings, g->cyls, g->heads, g->secs, g->serial_offset)) {
		show_message(T("O disco do jogo nao pode ser lido. Veja o LEIA-ME."));
		xsdk_log_write("ki360: the disk can't be opened");
		return 1;
	}
	if (ide_chd_sha1() && strcmp(ide_chd_sha1(), g->chd_sha1)) xsdk_log_write("ki360: this CHD isn't MAME's (%s)", ide_chd_sha1());
	if (!sound_init("")) xsdk_log_write("ki360: sound ROMs missing, no sound");
	zip_close();
	hw.dsw = (uint32_t)flag_file("ki_dsw.txt", (int)options_dsw());
	const int difficulty_was = adjust_difficulty();
	const bool difficulty_set = opt[O_DIFFICULTY] && adjust_set_difficulty(opt[O_DIFFICULTY]);
	xsdk_log_write("ki360: switches %08x, difficulty %d of 5, %s", (unsigned)hw.dsw, difficulty_was, difficulty_set ? "changed by the options" : "as saved");
	if (opt[O_DIFFICULTY] && !difficulty_set) xsdk_log_write("ki360: the difficulty couldn't be changed: the game hasn't saved its settings yet");
	audio_gain = (float)opt[O_VOLUME] / 10.0f;

	// Xenia won't let a title write its executable pages: the interpreter there. tests/ runs the translator under qemu.
	const int use_jit = screen && flag_file("ki_interp.txt", 0) == 0;
	jit_verify = flag_file("ki_verify.txt", 0) != 0;
	jit_chain = screen && flag_file("ki_nochain.txt", 0) == 0;
	jit_bulk = flag_file("ki_nobulk.txt", 0) == 0;
	if (use_jit) jit_init();
	slice_cycles = use_jit && !jit_verify && flag_file("ki_slice256.txt", 0) == 0 ? 1024 : 256;
	cpu_reset();
	rec_init();
	load_script();

	const int hash_stop = flag_file("ki_hash.txt", 0);
	const int dump_every = flag_file("ki_dump.txt", 0);
	const int stop_at = flag_file("ki_stop.txt", 0);
	const int ram_at = flag_file("ki_ramat.txt", 0);

	filter = flag_file("ki_filter.txt", opt[O_FILTER]) % FILTERS;
	wide = flag_file("ki_wide.txt", opt[O_WIDE]) != 0;
	opt[O_LINES] = flag_file("ki_lines.txt", opt[O_LINES]) % 5;
	const int pause_at = flag_file("ki_pauseat.txt", 0);
	// Keep the accelerated period before either game's attract audio.
	const uint32_t cabinet_volume_frame = gi == 0 ? 400 : 460;
	const uint32_t boot_skip = (uint32_t)flag_file("ki_bootskip.txt",
		opt[O_FAST_BOOT] && !scripted && !hash_stop && !dump_every ? 240 : 0);
	const bool test_training = flag_file("ki_training.txt", 0) != 0;
	HANDLE dsp_h = 0;
	if (flag_file("ki_dspsync.txt", 0) == 0) {
		sound_async = true;
		if (!NT_SUCCESS(xsdk_thread_create_on(&dsp_h, 0, dsp_thread, NULL, 4))) sound_async = false;
	}
	xsdk_log_write("ki360: sound board %s", sound_async ? "on its own core" : "on the game's thread");
	HANDLE ide_h = 0;
	ide_preload = flag_file("ki_nopreload.txt", 0) == 0;
	if (flag_file("ki_idesync.txt", 0) == 0 && ide_async_begin() &&
		!NT_SUCCESS(xsdk_thread_create_on(&ide_h, 0, ide_thread, NULL, 1))) ide_async_end();
	xsdk_log_write("ki360: disk %s, blocks of %u bytes, copies of the data port %s", ide_is_async() ? "on its own core" : "on the game's thread",
		(unsigned)ide_block_size(), jit_bulk ? "on" : "off");
	HANDLE audio_h = 0, save_h = 0;
	if (!nosave && !NT_SUCCESS(xsdk_thread_create_on(&save_h, 0, save_thread, NULL, 3))) save_h = 0;
	const NTSTATUS audio_status = xsdk_audio_open(0);
	if (NT_SUCCESS(audio_status)) {
		const NTSTATUS thread_status = xsdk_thread_create_on(&audio_h, 0, audio_thread, NULL, 5);
		if (!NT_SUCCESS(thread_status)) {
			audio_h = 0;
			xsdk_log_write("ki360: audio thread failed: 0x%08X", (unsigned)thread_status);
		}
	}
	xsdk_log_write("ki360: audio open 0x%08X, feeder %s", (unsigned)audio_status, audio_h ? "running" : "unavailable");

	uint32_t frame = 0;
	uint64_t run_t = 0, upload_t = 0, audio_t = 0, last_report = ticks(), flush_t = 0, show_t = 0, dsp_last = 0, disk_last = 0, run_longest = 0;
	uint32_t credit_frames = 480, start_hold = 0, last_b = 0;
	bool wait_release = false, other_game = false, restart = false, preload_logged = false;
	uint64_t longest_compile = 0, longest_disk = 0, compile_last = 0;
	const uint64_t boot_began = ticks();
	uint64_t fps_last = boot_began;
	jit_stats_t last = jit_stats;
	for (;;) {
		frame++;
		bool pause_now = pause_at && (int)frame == pause_at;
		if (scripted) apply_script((int)frame);
		else {
			uint32_t b0, b1;
			const uint32_t p0 = pad_bits(0, &b0), p1 = pad_bits(1, &b1);
			hw.p1 = ~p0;
			hw.p2 = ~p1;
			// The game needs a tap of Start for itself, so the menu takes half a second's hold of it; or Back in free play, where the
			// game has no use for a coin.
			start_hold = b0 & INPUT_GAMEPAD_START ? start_hold + 1 : 0;
			if (start_hold == 30) pause_now = true;
			if (!opt[O_COINS]) {
				if ((b0 & INPUT_GAMEPAD_BACK) && !(last_b & INPUT_GAMEPAD_BACK)) pause_now = true;
				hw.p1 |= IN_COIN;
			}
			if (wait_release) {
				if (b0) hw.p1 = 0xffffffffu;
				else wait_release = false;
			}
			last_b = b0;
		}
		if (pause_now && have_screen && !wait_release) {
			const int difficulty_before = opt[O_DIFFICULTY];
			const int action = options_screen(last_tex, true);
			// The board reads its difficulty only when it's switched on: a new one starts the game over, as an operator would.
			if (action == PAUSE_RESUME && opt[O_DIFFICULTY] && opt[O_DIFFICULTY] != difficulty_before &&
				adjust_set_difficulty(opt[O_DIFFICULTY])) {
				xsdk_log_write("ki360: difficulty %d chosen in the game: starting it over", opt[O_DIFFICULTY]);
				show_message(T("Nova dificuldade: o jogo recome\xc3\xa7""a..."));
				restart = true;
				break;
			}
			filter = opt[O_FILTER];
			wide = opt[O_WIDE];
			audio_gain = (float)opt[O_VOLUME] / 10.0f;
			hw.p1 = hw.p2 = 0xffffffffu;
			wait_release = true;
			start_hold = 0;
			last_report = fps_last = ticks();
			if (action == PAUSE_OTHER_GAME) { other_game = true; break; }
			if (action == PAUSE_QUIT) break;
		}
		if (opt[O_TRAINING] || test_training) training_apply();
		const uint64_t t0 = ticks(), compile_before = jit_stats.compile_ticks, disk_before = ide_wait_ticks;
		run_frame();
		if (!scripted && frame == cabinet_volume_frame) {
			const bool ready = sound_set_cabinet_volume(0xff);
			xsdk_log_write("ki360: frame %u: cabinet volume command %s", (unsigned)frame, ready ? "acknowledged" : "timed out or busy");
		}
		const uint64_t run_now = ticks() - t0;
		run_t += run_now;
		if (run_now > run_longest) {
			run_longest = run_now;
			longest_compile = jit_stats.compile_ticks - compile_before;
			longest_disk = ide_wait_ticks - disk_before;
		}
		if (ide_preload_state == 2 && !preload_logged) {
			preload_logged = true;
			xsdk_log_write("ki360: the disk's %u MB in memory, read in %.1f s", (unsigned)ide_preload_mb, (double)ide_preload_ticks / TICKS_MS / 1000.0);
		}
		static bool unpack_logged;
		if (ide_unpack_state >= 2 && !unpack_logged) {
			unpack_logged = true;
			xsdk_log_write("ki360: the disk unpacked into memory: %llu blocks in %.1f s (%s)", (unsigned long long)ide_unpack_count,
				(double)ide_unpack_ticks / TICKS_MS / 1000.0, ide_unpack_state == 2 ? "done" : "not possible");
		}
		const uint64_t t1 = ticks();
		const bool skipping = frame <= boot_skip;
		feed_audio(skipping);
		audio_t += ticks() - t1;
		if (opt[O_RUMBLE]) rumble_update();
		if (opt[O_FPS] && frame % 30 == 0) {
			const uint64_t now = ticks();
			const double rate = now > fps_last ? 30000.0 * TICKS_MS / (double)(now - fps_last) : 0.0;
			snprintf(fps_text, sizeof fps_text, "FPS %.0f", rate > 9999.0 ? 9999.0 : rate);
			fps_last = now;
		}
		const uint64_t t2 = ticks();
		if (skipping) {
			if (have_screen && frame % 30 == 1) show_frame(frame, NULL, &upload_t, true);
			if (frame == boot_skip) xsdk_log_write("ki360: the quick start ended %.1f s after the game began", (double)(ticks() - boot_began) / TICKS_MS / 1000.0);
		} else {
			const bool blank = frame <= 600 && boot_test_pattern();
			if (have_screen) show_frame(frame, credit_frames ? T("Port feito por Matherzin, baseado no UltraCombo") : NULL, &upload_t, blank);
			if (credit_frames && !blank) credit_frames--;
		}
		show_t += ticks() - t2;
		if (dump_every && frame % (uint32_t)dump_every == 0) {
			dump_frame((int)frame);
			if (have_offscreen) dump_gpu_frame((int)frame);
		}
		if (hash_stop && frame % 20 == 0) {
			extern uint64_t ki_audio_hash;
			xsdk_log_write("ki360 hash %u: %016llx audio %016llx cycles %llu pc %08x", (unsigned)frame, (unsigned long long)ki_hash(),
				(unsigned long long)ki_audio_hash, (unsigned long long)cpu.cycles, (unsigned)cpu.pc);
			if ((int)frame == ram_at) {
				FILE *o = fopen("cache:\ki_ram.bin", "wb");
				if (o) { fwrite(ram, 1, RAM_SIZE, o); fclose(o); }
			}
			if (test_training) xsdk_log_write("ki360 health %u: %d %d, clock %d%d", (unsigned)frame, health_now(0), health_now(1), ram2[game.timer_tens], ram2[game.timer_ones]);
		}
		if ((frame % 600) == 0) {
			const uint64_t now = ticks();
			const double wall_ms = (double)(now - last_report) / TICKS_MS;
			XsdkPresentStats ps_st;
			memset(&ps_st, 0, sizeof ps_st);
			if (screen) xsdk_present_stats(&ps_st);
			xsdk_log_write("ki360: frame %u: %.1f fps, emulation %.2f ms, sound %.2f ms, picture %.2f ms, drawing and waiting for the screen %.2f ms a frame, sound board's core %.2f ms a frame, missed %u, audio underruns %u",
				(unsigned)frame, 600000.0 / wall_ms, (double)run_t / TICKS_MS / 600, (double)audio_t / TICKS_MS / 600,
				(double)upload_t / TICKS_MS / 600, (double)(show_t - upload_t) / TICKS_MS / 600, (double)(sound_busy - dsp_last) / TICKS_MS / 600,
				(unsigned)ps_st.missed, (unsigned)audio_underruns);
			dsp_last = sound_busy;
			xsdk_log_write("ki360: sound level %.0f of 32768 (RMS), %u samples", sound_samples ? sqrt(sound_energy / sound_samples) : 0.0,
				(unsigned)sound_samples);
			sound_energy = 0;
			sound_samples = 0;
			show_t = 0;
			xsdk_log_write("ki360: longest emulation of a frame %.2f ms (translating %.2f, waiting for the disk %.2f), waiting for the disk %.2f ms a frame, translating %.2f ms a frame, disk words copied %llu",
				(double)run_longest / TICKS_MS, (double)longest_compile / TICKS_MS, (double)longest_disk / TICKS_MS,
				(double)(ide_wait_ticks - disk_last) / TICKS_MS / 600, (double)(jit_stats.compile_ticks - compile_last) / TICKS_MS / 600,
				(unsigned long long)jit_stats.disk_words);
			disk_last = ide_wait_ticks;
			compile_last = jit_stats.compile_ticks;
			// A disk with no valid settings yet: when the game has written them, the choice goes in, for the next time it opens.
			const int difficulty_now = adjust_difficulty();
			xsdk_log_write("ki360: difficulty now %d of 5", difficulty_now);
			if (opt[O_DIFFICULTY] && difficulty_now != opt[O_DIFFICULTY] && adjust_set_difficulty(opt[O_DIFFICULTY]))
				xsdk_log_write("ki360: difficulty set to %d, for when the game next opens", opt[O_DIFFICULTY]);
			run_longest = 0;
			xsdk_log_write("ki360: jit blocks %llu, %llu KB, flushes %llu, enters %llu, slow loads %llu, slow stores %llu, interpreted ops %llu (%.0f, %.0f, %.0f a frame)",
				(unsigned long long)jit_stats.blocks, (unsigned long long)(jit_stats.code_bytes >> 10), (unsigned long long)jit_stats.flushes,
				(unsigned long long)jit_stats.enters, (unsigned long long)jit_stats.slow_loads, (unsigned long long)jit_stats.slow_stores,
				(unsigned long long)jit_stats.ops, (double)(jit_stats.slow_loads - last.slow_loads) / 600,
				(double)(jit_stats.slow_stores - last.slow_stores) / 600, (double)(jit_stats.ops - last.ops) / 600);
			if (jit_verify)
				xsdk_log_write("ki360: verifier: %llu blocks compared, %llu skipped, %llu mismatches", (unsigned long long)jit_stats.verified,
					(unsigned long long)jit_stats.skipped, (unsigned long long)jit_stats.mismatches);
			char ops[256] = "";
			int n = 0;
			for (int i = 0; i < 64; i++) {
				if (jit_stats.op_count[i] - last.op_count[i] > 600 && n < 200)
					n += snprintf(ops + n, sizeof ops - (size_t)n, " %02x:%llu", i, (unsigned long long)((jit_stats.op_count[i] - last.op_count[i]) / 600));
			}
			if (n) xsdk_log_write("ki360: interpreted by opcode, a frame:%s", ops);
			last = jit_stats;
			last_report = now;
			run_t = upload_t = audio_t = 0;
			if (!nosave && ide_flush_take()) {
				if (save_h) save_asked = save_asked + 1;
				else ide_flush_write();
			}
		}
		if ((hash_stop && (int)frame >= hash_stop) || (stop_at && (int)frame >= stop_at)) break;
	}
	(void)flush_t;
	save_stop = true;
	while (save_busy) xsdk_thread_sleep(5);
	if (!nosave) ide_flush();
	audio_stop = true;
	dsp_stop = true;
	ide_stop = true;
	if (audio_h) {
		NtWaitForSingleObjectEx(audio_h, 0, 0, NULL);
		NtClose(audio_h);
	}
	if (NT_SUCCESS(audio_status)) {
		const NTSTATUS closed = xsdk_audio_close();
		xsdk_log_write("ki360: audio close 0x%08X", (unsigned)closed);
	}
	xsdk_log_write("ki360: leaving at frame %u", (unsigned)frame);
	// The cleanest way back to the choice of game: the .xex again, from nothing.
	if (other_game && xsdk_launch(ExLoadedImageName, NULL, 0) != 0) xsdk_log_write("ki360: the .xex can't be opened again");
	const char again = gi == 0 ? '1' : '2';
	if (restart && xsdk_launch(ExLoadedImageName, &again, 1) != 0) xsdk_log_write("ki360: the .xex can't be opened again");
	return 0;
}
