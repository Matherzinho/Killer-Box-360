// ki360: the console's menu, after the other ports' (Star Fox 64's sf360_menu.cpp, Diddy Kong Racing's dkr360_menu.cpp):
// tabs (LB/RB), rows (D-pad or stick), A changes or confirms, B goes back. ki_main.c runs it while the game is stopped: it
// draws the picture behind, then each frame here reads the pad it is given and draws Dear ImGui's lists into Xenos.
// The options themselves stay in ki_main.c (ki_opcoes.cfg); the menu reads and changes them through ki_options.h.

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

extern "C" {
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/shader.h"
#include "xsdk/texture.h"
#include "xsdk/xam.h"
#include "KillerInstinct_shaders.h"
}

#include "ki_options.h"
#include "ki360_font_roboto.h"

namespace {

enum : unsigned { IN_UP = 0x0040, IN_DOWN = 0x0080, IN_LEFT = 0x0100, IN_RIGHT = 0x0200 };

// ------------------------------------------------------------------------------------------------ words

// One text in the menu's five languages: Portuguese, English, Spanish, Italian, French.
const char* L(const char* pt, const char* en, const char* es, const char* it, const char* fr) {
    switch (ki_opt(O_LANGUAGE)) {
        case LANG_EN: return en;
        case LANG_ES: return es;
        case LANG_IT: return it;
        case LANG_FR: return fr;
        default: return pt;
    }
}

// ------------------------------------------------------------------------------------------------ items

enum Kind { K_CHOICE, K_PERCENT, K_ACTION, K_INFO, K_BUTTON };

struct Item {
    Kind kind;
    std::function<const char*()> label, desc;
    int option = -1;                       // K_CHOICE, K_PERCENT, K_BUTTON: the O_* it shows
    std::function<int()> get;              // a choice that isn't a plain option (the layout)
    std::function<void(int)> set;
    int count = 0;
    std::function<const char*(int)> name;
    std::function<void()> run;             // K_ACTION
    bool confirm = false;
    int result = -1;                       // K_ACTION: a PAUSE_* to leave the menu with
    const char* info = "";                 // K_INFO
};

struct Tab {
    std::function<const char*()> label;
    std::vector<Item> items;
};

Item Option(int o, std::function<const char*()> desc) {
    Item i{};
    i.kind = o == O_VOLUME ? K_PERCENT : o >= O_MAP_HQ && o <= O_MAP_LF ? K_BUTTON : K_CHOICE;
    i.option = o;
    i.label = [o] { return ki_opt_label(o); };
    i.desc = std::move(desc);
    return i;
}

Item Action(std::function<const char*()> label, std::function<const char*()> desc, int result, std::function<void()> run,
            bool confirm) {
    Item i{};
    i.kind = K_ACTION;
    i.label = std::move(label);
    i.desc = std::move(desc);
    i.result = result;
    i.run = std::move(run);
    i.confirm = confirm;
    return i;
}

Item Info(std::function<const char*()> label, const char* info, std::function<const char*()> desc) {
    Item i{};
    i.kind = K_INFO;
    i.label = std::move(label);
    i.info = info;
    i.desc = std::move(desc);
    return i;
}

int Count(const Item& item) {
    return item.option >= 0 ? ki_opt_count(item.option) : item.count;
}

int Get(const Item& item) {
    return item.get ? item.get() : ki_opt(item.option);
}

void Change(Item& item, int dir) {
    const int n = Count(item);
    if (n <= 0) return;
    const int v = ((Get(item) + (dir == 0 ? 1 : dir)) % n + n) % n;
    if (item.set) item.set(v);
    else ki_opt_put(item.option, v);
}

std::string ValueText(const Item& item) {
    switch (item.kind) {
        case K_CHOICE:
        case K_PERCENT:
        case K_BUTTON:
            return item.name ? item.name(Get(item)) : ki_opt_value(item.option, Get(item));
        case K_INFO:
            return item.info;
        default:
            return "";
    }
}

std::vector<Tab> BuildTabs(bool inGame) {
    std::vector<Tab> tabs;
    Item layout{};
    layout.kind = K_CHOICE;
    layout.label = [] { return L("Predefini\xc3\xa7\xc3\xa3o dos golpes", "Button preset", "Disposici\xc3\xb3n predefinida",
                                 "Schema predefinito", "Disposition pr\xc3\xa9""d\xc3\xa9""finie"); };
    layout.desc = [] { return L("Tr\xc3\xaas arranjos prontos para os socos e chutes. Mexer em um golpe abaixo vira \"Personalizado\".",
                                "Three ready-made layouts for punches and kicks. Changing an attack below makes it \"Custom\".",
                                "Tres disposiciones listas para pu\xc3\xb1""etazos y patadas. Cambiar un golpe abajo la vuelve \"Personalizada\".",
                                "Tre schemi pronti per pugni e calci. Cambiare un colpo qui sotto lo rende \"Personalizzato\".",
                                "Trois dispositions pr\xc3\xaates pour les poings et les pieds. Changer un coup plus bas la rend \"Personnalis\xc3\xa9""e\"."); };
    layout.count = LAYOUTS;
    layout.get = [] { return ki_layout_now(); };
    layout.set = [](int v) { ki_layout_apply(v % LAYOUTS); };
    layout.name = [](int v) -> const char* {
        return v < LAYOUTS ? ki_opt_value(O_LAYOUT, v)
                           : L("Personalizado", "Custom", "Personalizada", "Personalizzato", "Personnalis\xc3\xa9""e");
    };

    Tab general{ [] { return L("Geral", "General", "General", "Generale", "G\xc3\xa9n\xc3\xa9ral"); }, {} };
    if (inGame) {
        general.items.push_back(Action([] { return L("Continuar", "Resume", "Continuar", "Riprendi", "Reprendre"); },
                                       [] { return L("Volta para a luta.", "Back to the fight.", "Vuelve a la pelea.",
                                                     "Torna al combattimento.", "Retour au combat."); },
                                       PAUSE_RESUME, nullptr, false));
        general.items.push_back(Action([] { return L("Escolher outro jogo", "Choose another game", "Elegir otro juego",
                                                     "Scegli un altro gioco", "Choisir un autre jeu"); },
                                       [] { return L("Volta para a tela de escolha entre Killer Instinct e Killer Instinct 2.",
                                                     "Back to the choice between Killer Instinct and Killer Instinct 2.",
                                                     "Vuelve a la elecci\xc3\xb3n entre Killer Instinct y Killer Instinct 2.",
                                                     "Torna alla scelta tra Killer Instinct e Killer Instinct 2.",
                                                     "Retour au choix entre Killer Instinct et Killer Instinct 2."); },
                                       PAUSE_OTHER_GAME, nullptr, true));
        general.items.push_back(Action([] { return L("Sair do jogo", "Quit the game", "Salir del juego", "Esci dal gioco",
                                                     "Quitter le jeu"); },
                                       [] { return L("Fecha o jogo e volta para o painel. Os recordes ficam guardados.",
                                                     "Closes the game and goes back to the dashboard. High scores are kept.",
                                                     "Cierra el juego y vuelve al panel. Los r\xc3\xa9""cords se guardan.",
                                                     "Chiude il gioco e torna alla dashboard. I record restano salvati.",
                                                     "Ferme le jeu et revient au tableau de bord. Les records sont gard\xc3\xa9s."); },
                                       PAUSE_QUIT, nullptr, true));
    }
    general.items.push_back(Option(O_LANGUAGE, [] {
        return L("O idioma deste menu. O jogo de fliperama tem os textos s\xc3\xb3 em ingl\xc3\xaas.",
                 "This menu's language. The arcade game itself is in English only.",
                 "El idioma de este men\xc3\xba. El juego de recreativa tiene los textos solo en ingl\xc3\xa9s.",
                 "La lingua di questo men\xc3\xb9. Il gioco arcade ha i testi solo in inglese.",
                 "La langue de ce menu. Le jeu d'arcade lui-m\xc3\xaame est seulement en anglais.");
    }));
    general.items.push_back(Option(O_FPS, [] {
        return L("Um contador de quadros por segundo no canto da tela.", "A frames-per-second counter in the corner of the screen.",
                 "Un contador de fotogramas por segundo en la esquina de la pantalla.",
                 "Un contatore di fotogrammi al secondo nell'angolo dello schermo.",
                 "Un compteur d'images par seconde dans le coin de l'\xc3\xa9""cran.");
    }));
    general.items.push_back(Option(O_FAST_BOOT, [] {
        return L("Pula a espera da m\xc3\xa1quina ligando (os primeiros 20 segundos) mostrando \"Carregando...\".",
                 "Skips the machine's start-up wait (the first 20 seconds), showing \"Loading...\".",
                 "Salta la espera del arranque de la m\xc3\xa1quina (los primeros 20 segundos) mostrando \"Cargando...\".",
                 "Salta l'attesa dell'avvio della macchina (i primi 20 secondi) mostrando \"Caricamento...\".",
                 "Saute l'attente du d\xc3\xa9marrage de la machine (les 20 premi\xc3\xa8res secondes) en affichant \"Chargement...\".");
    }));
    general.items.push_back(Action([] { return L("Restaurar padr\xc3\xb5""es", "Restore defaults", "Restaurar valores",
                                                 "Ripristina predefiniti", "R\xc3\xa9glages d'usine"); },
                                   [] { return L("Volta todas as op\xc3\xa7\xc3\xb5""es ao valor inicial, menos o idioma.",
                                                 "Puts every option back to its starting value, except the language.",
                                                 "Devuelve todas las opciones a su valor inicial, salvo el idioma.",
                                                 "Riporta tutte le opzioni al valore iniziale, tranne la lingua.",
                                                 "Remet toutes les options \xc3\xa0 leur valeur de d\xc3\xa9part, sauf la langue."); },
                                   -1, [] { ki_opt_defaults(); }, true));
    tabs.push_back(std::move(general));

    tabs.push_back({ [] { return L("Jogo", "Game", "Juego", "Gioco", "Jeu"); },
                     {
                         Option(O_DIFFICULTY, [] {
                             return L("A dificuldade da m\xc3\xa1quina. Mudar durante a partida recome\xc3\xa7""a o jogo, como faria o dono do fliperama.",
                                      "The machine's difficulty. Changing it mid-game starts the game over, as an arcade owner would.",
                                      "La dificultad de la m\xc3\xa1quina. Cambiarla en la partida reinicia el juego, como har\xc3\xad""a el due\xc3\xb1o del sal\xc3\xb3n.",
                                      "La difficolt\xc3\xa0 della macchina. Cambiarla in partita riavvia il gioco, come farebbe il gestore.",
                                      "La difficult\xc3\xa9 de la machine. La changer en partie relance le jeu, comme le ferait l'exploitant.");
                         }),
                         Option(O_BLOOD, [] {
                             return L("Quanto sangue aparece nos golpes. Vale ao abrir o jogo.", "How much blood the hits show. Applies when the game opens.",
                                      "Cu\xc3\xa1nta sangre muestran los golpes. Vale al abrir el juego.", "Quanto sangue mostrano i colpi. Vale all'avvio del gioco.",
                                      "La quantit\xc3\xa9 de sang des coups. S'applique au lancement du jeu.");
                         }),
                         Option(O_BLOOD_COLOUR, [] {
                             return L("S\xc3\xb3 no Killer Instinct 1: sangue vermelho ou branco. Vale ao abrir o jogo.",
                                      "Killer Instinct 1 only: red or white blood. Applies when the game opens.",
                                      "Solo en Killer Instinct 1: sangre roja o blanca. Vale al abrir el juego.",
                                      "Solo in Killer Instinct 1: sangue rosso o bianco. Vale all'avvio del gioco.",
                                      "Killer Instinct 1 seulement : sang rouge ou blanc. S'applique au lancement du jeu.");
                         }),
                         Option(O_FINISHING, [] {
                             return L("Liga ou desliga os golpes finais (No Mercy, Humiliation). Vale ao abrir o jogo.",
                                      "Turns the finishing moves (No Mercy, Humiliation) on or off. Applies when the game opens.",
                                      "Activa o desactiva los golpes finales (No Mercy, Humiliation). Vale al abrir el juego.",
                                      "Attiva o disattiva le mosse finali (No Mercy, Humiliation). Vale all'avvio del gioco.",
                                      "Active ou d\xc3\xa9sactive les coups de gr\xc3\xa2""ce (No Mercy, Humiliation). S'applique au lancement du jeu.");
                         }),
                         Option(O_COINS, [] {
                             return L("Jogo livre, ou fichas como no fliperama (Back p\xc3\xb5""e uma ficha; o menu passa a abrir segurando Start).",
                                      "Free play, or coins as in the arcade (Back inserts one; the menu then opens by holding Start).",
                                      "Juego libre, o fichas como en la recreativa (Back mete una; el men\xc3\xba se abre manteniendo Start).",
                                      "Gioco libero, o gettoni come in sala (Back ne inserisce uno; il men\xc3\xb9 si apre tenendo Start).",
                                      "Jeu libre, ou cr\xc3\xa9""dits comme en salle (Back en ajoute un ; le menu s'ouvre en maintenant Start).");
                         }),
                         Option(O_DEMO_SOUND, [] {
                             return L("Som durante a demonstra\xc3\xa7\xc3\xa3o, quando ningu\xc3\xa9m est\xc3\xa1 jogando. Vale ao abrir o jogo.",
                                      "Sound during the attract demo, when nobody is playing. Applies when the game opens.",
                                      "Sonido durante la demostraci\xc3\xb3n, cuando nadie juega. Vale al abrir el juego.",
                                      "Suono durante la demo, quando nessuno gioca. Vale all'avvio del gioco.",
                                      "Son pendant la d\xc3\xa9mo, quand personne ne joue. S'applique au lancement du jeu.");
                         }),
                         Option(O_TRAINING, [] {
                             return L("Para treinar combos: a vida volta sozinha e o rel\xc3\xb3gio n\xc3\xa3o corre.",
                                      "For practising combos: health refills by itself and the clock stops.",
                                      "Para practicar combos: la vida se recupera sola y el reloj se para.",
                                      "Per allenare le combo: la vita si ricarica da sola e il tempo si ferma.",
                                      "Pour travailler les combos : la vie se recharge seule et le chrono s'arr\xc3\xaate.");
                         }),
                     } });

    tabs.push_back({ [] { return L("V\xc3\xad""deo", "Video", "V\xc3\xad""deo", "Video", "Vid\xc3\xa9o"); },
                     {
                         Option(O_FILTER, [] {
                             return L("Como a imagem de 320x240 \xc3\xa9 ampliada: n\xc3\xadtida, em pixels, suave, Catmull-Rom ou Scale3x.",
                                      "How the 320x240 picture is enlarged: sharp, pixels, smooth, Catmull-Rom or Scale3x.",
                                      "C\xc3\xb3mo se ampl\xc3\xad""a la imagen de 320x240: n\xc3\xadtida, p\xc3\xadxeles, suave, Catmull-Rom o Scale3x.",
                                      "Come viene ingrandita l'immagine 320x240: nitida, pixel, morbida, Catmull-Rom o Scale3x.",
                                      "Comment l'image 320x240 est agrandie : nette, pixels, douce, Catmull-Rom ou Scale3x.");
                         }),
                         Option(O_WIDE, [] {
                             return L("4:3 \xc3\xa9 a imagem original com barras pretas; 16:9 estica para a tela toda.",
                                      "4:3 is the original picture with black bars; 16:9 stretches it to the whole screen.",
                                      "4:3 es la imagen original con barras negras; 16:9 la estira a toda la pantalla.",
                                      "4:3 \xc3\xa8 l'immagine originale con bande nere; 16:9 la allarga a tutto lo schermo.",
                                      "4:3 est l'image d'origine avec des bandes noires ; 16:9 l'\xc3\xa9tire sur tout l'\xc3\xa9""cran.");
                         }),
                         Option(O_LINES, [] {
                             return L("Linhas de varredura como num monitor de fliperama; CRT soma a m\xc3\xa1scara de cores.",
                                      "Scanlines like an arcade monitor; CRT adds the colour mask.",
                                      "L\xc3\xadneas de barrido como un monitor de recreativa; CRT suma la m\xc3\xa1scara de color.",
                                      "Linee di scansione come un monitor arcade; CRT aggiunge la maschera dei colori.",
                                      "Lignes de balayage comme un moniteur d'arcade ; CRT ajoute le masque de couleurs.");
                         }),
                     } });

    tabs.push_back({ [] { return L("\xc3\x81udio", "Audio", "Audio", "Audio", "Audio"); },
                     {
                         Option(O_VOLUME, [] {
                             return L("O volume do jogo todo.", "The volume of the whole game.", "El volumen de todo el juego.",
                                      "Il volume di tutto il gioco.", "Le volume de tout le jeu.");
                         }),
                     } });

    Tab controls{ [] { return L("Controles", "Controls", "Controles", "Comandi", "Commandes"); }, {} };
    controls.items.push_back(layout);
    static const char* const kAttackDesc[6][5] = {
        { "Soco r\xc3\xa1pido: o mais veloz, abre combos.", "Quick punch: the fastest, opens combos.", "Pu\xc3\xb1""etazo r\xc3\xa1pido: el m\xc3\xa1s veloz, abre combos.", "Pugno rapido: il pi\xc3\xb9 veloce, apre le combo.", "Poing rapide : le plus vif, ouvre les combos." },
        { "Soco m\xc3\xa9""dio.", "Medium punch.", "Pu\xc3\xb1""etazo medio.", "Pugno medio.", "Poing moyen." },
        { "Soco forte: lento e pesado.", "Fierce punch: slow and heavy.", "Pu\xc3\xb1""etazo fuerte: lento y pesado.", "Pugno forte: lento e pesante.", "Poing fort : lent et lourd." },
        { "Chute r\xc3\xa1pido: o mais veloz, abre combos.", "Quick kick: the fastest, opens combos.", "Patada r\xc3\xa1pida: la m\xc3\xa1s veloz, abre combos.", "Calcio rapido: il pi\xc3\xb9 veloce, apre le combo.", "Pied rapide : le plus vif, ouvre les combos." },
        { "Chute m\xc3\xa9""dio.", "Medium kick.", "Patada media.", "Calcio medio.", "Pied moyen." },
        { "Chute forte: lento e pesado.", "Fierce kick: slow and heavy.", "Patada fuerte: lenta y pesada.", "Calcio forte: lento e pesante.", "Pied fort : lent et lourd." },
    };
    for (int a = 0; a < 6; a++) {
        controls.items.push_back(Option(O_MAP_HQ + a, [a] {
            const char* const* d = kAttackDesc[a];
            return L(d[0], d[1], d[2], d[3], d[4]);
        }));
    }
    controls.items.push_back(Option(O_RUMBLE, [] {
        return L("O controle vibra quando o seu lutador apanha, mais forte nos golpes pesados.",
                 "The controller rumbles when your fighter is hit, harder on heavy blows.",
                 "El mando vibra cuando tu luchador recibe golpes, m\xc3\xa1s fuerte con los pesados.",
                 "Il controller vibra quando il tuo lottatore viene colpito, pi\xc3\xb9 forte sui colpi pesanti.",
                 "La manette vibre quand votre combattant est touch\xc3\xa9, plus fort sur les coups lourds.");
    }));
    tabs.push_back(std::move(controls));

    tabs.push_back({ [] { return L("Cr\xc3\xa9""ditos", "Credits", "Cr\xc3\xa9""ditos", "Crediti", "Cr\xc3\xa9""dits"); },
                     {
                         Info([] { return L("Port para Xbox 360", "Xbox 360 port", "Port para Xbox 360", "Port per Xbox 360", "Portage Xbox 360"); },
                              "Matherzin",
                              [] { return L("Killer Instinct 1 e 2 no Xbox 360, portados por Matherzin.",
                                            "Killer Instinct 1 and 2 on the Xbox 360, ported by Matherzin.",
                                            "Killer Instinct 1 y 2 en la Xbox 360, portados por Matherzin.",
                                            "Killer Instinct 1 e 2 su Xbox 360, portati da Matherzin.",
                                            "Killer Instinct 1 et 2 sur Xbox 360, port\xc3\xa9s par Matherzin."); }),
                         Info([] { return L("Emulador base", "Base emulator", "Emulador base", "Emulatore di base", "\xc3\x89mulateur de base"); },
                              "UltraCombo (thefixinhixon)",
                              [] { return L("O emulador da placa de fliperama em que este port se baseia (MIT).",
                                            "The arcade board emulator this port is built on (MIT).",
                                            "El emulador de la placa de recreativa en que se basa este port (MIT).",
                                            "L'emulatore della scheda arcade su cui si basa questo port (MIT).",
                                            "L'\xc3\xa9mulateur de la carte d'arcade sur lequel ce portage repose (MIT)."); }),
                         Info([] { return L("Ferramentas", "Toolchain", "Herramientas", "Strumenti", "Outils"); }, "xsdk",
                              [] { return L("O SDK livre de Xbox 360 que compila o jogo para o console.",
                                            "The free Xbox 360 SDK that builds the game for the console.",
                                            "El SDK libre de Xbox 360 que compila el juego para la consola.",
                                            "L'SDK libero per Xbox 360 che compila il gioco per la console.",
                                            "Le SDK libre de la Xbox 360 qui compile le jeu pour la console."); }),
                         Info([] { return L("Menu", "Menu", "Men\xc3\xba", "Men\xc3\xb9", "Menu"); }, "Dear ImGui, Roboto",
                              [] { return L("Dear ImGui (MIT) desenha este menu, com a fonte Roboto (Apache 2.0).",
                                            "Dear ImGui (MIT) draws this menu, in the Roboto font (Apache 2.0).",
                                            "Dear ImGui (MIT) dibuja este men\xc3\xba, con la fuente Roboto (Apache 2.0).",
                                            "Dear ImGui (MIT) disegna questo men\xc3\xb9, con il font Roboto (Apache 2.0).",
                                            "Dear ImGui (MIT) dessine ce menu, avec la police Roboto (Apache 2.0)."); }),
                         Info([] { return L("Jogo", "Game", "Juego", "Gioco", "Jeu"); }, "Rare / Midway",
                              [] { return L("Killer Instinct pertence aos seus donos. Este port n\xc3\xa3o inclui o jogo: use os seus arquivos do MAME.",
                                            "Killer Instinct belongs to its owners. This port includes no game: use your own MAME files.",
                                            "Killer Instinct pertenece a sus due\xc3\xb1os. Este port no incluye el juego: usa tus archivos de MAME.",
                                            "Killer Instinct appartiene ai suoi proprietari. Questo port non include il gioco: usa i tuoi file MAME.",
                                            "Killer Instinct appartient \xc3\xa0 ses propri\xc3\xa9taires. Ce portage n'inclut pas le jeu : utilisez vos fichiers MAME."); }),
                     } });
    return tabs;
}

// ------------------------------------------------------------------------------------------------ pad

struct Pad {
    unsigned pressed = 0;
    bool up = false, down = false, left = false, right = false;
};

class PadReader {
  public:
    Pad Read(unsigned dirs, unsigned held, float dt) {
        Pad p;
        p.pressed = held & ~mPrev;
        mPrev = held;
        const bool d[4] = { (dirs & IN_UP) != 0, (dirs & IN_DOWN) != 0, (dirs & IN_LEFT) != 0, (dirs & IN_RIGHT) != 0 };
        bool fire[4];
        for (int i = 0; i < 4; i++) {
            fire[i] = false;
            if (!d[i]) {
                mHeld[i] = -1.0f;
                continue;
            }
            if (mHeld[i] < 0.0f) {
                fire[i] = true;
                mHeld[i] = 0.0f;
                mRepeat[i] = 0.38f;
            } else if ((mHeld[i] += dt) >= mRepeat[i]) {
                fire[i] = true;
                mRepeat[i] += 0.075f;
            }
        }
        p.up = fire[0];
        p.down = fire[1];
        p.left = fire[2];
        p.right = fire[3];
        return p;
    }
    void Reset(unsigned held) {
        mPrev = held | 0xffffu;      // whatever is down when the menu opens doesn't count until let go
        for (float& h : mHeld) h = 0.0f;
        for (float& r : mRepeat) r = 0.38f;
    }
    void Release(unsigned held) { mPrev &= held; }

  private:
    unsigned mPrev = 0xffffu;
    float mHeld[4] = { -1, -1, -1, -1 };
    float mRepeat[4] = {};
};

// ------------------------------------------------------------------------------------------------ drawing

ImFont* sFont = nullptr;
int sLogoW = 0, sLogoH = 0;   // the logo's texture (Dear ImGui's texture 2), when ki_logo.bin was there

ImU32 Col(int r, int g, int b, float a) {
    return IM_COL32(r, g, b, (int)(std::clamp(a, 0.0f, 1.0f) * 255.0f));
}

float Lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

ImVec2 Measure(float size, const char* s) {
    return sFont->CalcTextSizeA(size, FLT_MAX, 0.0f, s);
}

float Text(ImDrawList* dl, float size, ImVec2 pos, ImU32 col, const char* s) {
    dl->AddText(sFont, size, pos, col, s);
    return Measure(size, s).x;
}

void ButtonGlyph(ImDrawList* dl, ImVec2 c, float r, const char* letter, ImU32 col, float alpha) {
    dl->AddCircleFilled(c, r, col, 24);
    dl->AddCircle(c, r, Col(255, 255, 255, 0.35f * alpha), 24, 1.5f);
    const float size = r * 1.25f;
    const ImVec2 ts = Measure(size, letter);
    dl->AddText(sFont, size, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), Col(255, 255, 255, alpha), letter);
}

void ShoulderGlyph(ImDrawList* dl, ImVec2 c, const char* label, float alpha) {
    const float size = 17.0f;
    const ImVec2 ts = Measure(size, label);
    const ImVec2 a(c.x - ts.x * 0.5f - 9, c.y - 13), b(c.x + ts.x * 0.5f + 9, c.y + 13);
    dl->AddRectFilled(a, b, Col(58, 52, 70, 0.95f * alpha), 8.0f);
    dl->AddRect(a, b, Col(255, 255, 255, 0.35f * alpha), 8.0f, 0, 1.5f);
    dl->AddText(sFont, size, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), Col(240, 236, 250, alpha), label);
}

// A pad button in the Xbox colours, centred on c; returns its width.
float PadGlyph(ImDrawList* dl, ImVec2 c, int button, float alpha) {
    static const ImU32 kFace[4] = { IM_COL32(60, 170, 70, 255), IM_COL32(200, 50, 50, 255), IM_COL32(40, 110, 210, 255),
                                    IM_COL32(230, 180, 30, 255) };
    static const char* const kName[BUTTONS] = { "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "" };
    if (button < 4) {
        ButtonGlyph(dl, c, 14.0f, kName[button], kFace[button], alpha);
        return 28.0f;
    }
    if (button < BTN_NONE) {
        ShoulderGlyph(dl, c, kName[button], alpha);
        return Measure(17.0f, kName[button]).x + 18.0f;
    }
    return 0.0f;
}

// ------------------------------------------------------------------------------------------------ the menu

class Menu {
  public:
    void Open(bool inGame) {
        mInGame = inGame;
        mTabs = BuildTabs(inGame);
        mTab = std::clamp(mTab, 0, (int)mTabs.size() - 1);
        if (inGame) mTab = 0;
        mRow = 0;
        mConfirm = false;
        mFade = 0.0f;
        mSelY = mTabX = mTabW = -1.0f;
        mScroll = 0.0f;
        mPad.Reset(0);
    }

    int Frame(unsigned dirs, unsigned buttons, float dt) {
        Pad pad = mPad.Read(dirs, buttons, dt);
        const int r = HandleInput(pad);
        mFade = std::clamp(mFade + dt * 7.0f, 0.0f, 1.0f);
        DrawMenu(dt);
        return r;
    }

  private:
    std::vector<Item>& Items() { return mTabs[mTab].items; }

    int HandleInput(const Pad& pad) {
        std::vector<Item>& items = Items();
        if (mConfirm) {
            if (pad.left || pad.right) mConfirmYes = !mConfirmYes;
            if (pad.pressed & INPUT_GAMEPAD_A) {
                mConfirm = false;
                if (mConfirmYes) return Run(items[mRow]);
            } else if (pad.pressed & INPUT_GAMEPAD_B) {
                mConfirm = false;
            }
            return -1;
        }
        if (pad.pressed & (INPUT_GAMEPAD_B | INPUT_GAMEPAD_BACK)) return PAUSE_RESUME;
        if (mInGame && (pad.pressed & INPUT_GAMEPAD_START)) return PAUSE_RESUME;
        const int tabs = (int)mTabs.size();
        if (pad.pressed & INPUT_GAMEPAD_LEFT_SHOULDER) {
            mTab = (mTab + tabs - 1) % tabs;
            mRow = 0;
            mScroll = 0.0f;
        } else if (pad.pressed & INPUT_GAMEPAD_RIGHT_SHOULDER) {
            mTab = (mTab + 1) % tabs;
            mRow = 0;
            mScroll = 0.0f;
        }
        std::vector<Item>& now = Items();
        const int rows = (int)now.size();
        if (pad.up) mRow = (mRow + rows - 1) % rows;
        else if (pad.down) mRow = (mRow + 1) % rows;
        Item& item = now[mRow];
        if (item.kind == K_ACTION) {
            if (pad.pressed & (INPUT_GAMEPAD_A | INPUT_GAMEPAD_START)) {
                if (item.confirm) {
                    mConfirm = true;
                    mConfirmYes = false;
                } else {
                    return Run(item);
                }
            }
        } else if (item.kind != K_INFO) {
            if (pad.left) Change(item, -1);
            else if (pad.right) Change(item, 1);
            else if (pad.pressed & INPUT_GAMEPAD_A) Change(item, 0);
            else if (item.kind == K_PERCENT && (pad.pressed & INPUT_GAMEPAD_X)) ki_opt_put(item.option, 0);
        }
        return -1;
    }

    int Run(Item& item) {
        if (item.run) item.run();
        return item.result;
    }

    void DrawMenu(float dt) {
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        const float a = mFade;
        const float ease = 1.0f - (1.0f - a) * (1.0f - a);
        const float W = 1280.0f, H = 720.0f;

        dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), Col(4, 2, 10, 0.6f * a));
        const float pw = 920.0f, ph = 600.0f;
        const float px = (W - pw) * 0.5f, py = (H - ph) * 0.5f + (1.0f - ease) * 24.0f;
        const ImVec2 p0(px, py), p1(px + pw, py + ph);

        // Panel: dark steel to violet, a fire-orange border, a burning stripe under the header.
        dl->AddRectFilled(ImVec2(p0.x + 6, p0.y + 10), ImVec2(p1.x + 6, p1.y + 10), Col(0, 0, 0, 0.5f * a), 18.0f);
        dl->AddRectFilledMultiColor(p0, p1, Col(44, 36, 62, 0.97f * a), Col(44, 36, 62, 0.97f * a), Col(14, 10, 22, 0.97f * a),
                                    Col(14, 10, 22, 0.97f * a));
        dl->AddRect(p0, p1, Col(255, 120, 30, 0.65f * a), 18.0f, 0, 2.0f);

        // Header: the game's logo (ki_logo.bin, the player's own) before the title, or a little flame without it.
        float hx = p0.x + 36;
        const float hy = p0.y + 24;
        if (sLogoW) {
            const float lh = 82.0f, lw = lh * sLogoW / sLogoH;
            dl->AddImage((ImTextureID)2, ImVec2(hx - 8, hy - 18), ImVec2(hx - 8 + lw, hy - 18 + lh), ImVec2(0, 0), ImVec2(1, 1),
                         Col(255, 255, 255, a));
            hx += lw - 26;
        } else {
            dl->AddTriangleFilled(ImVec2(hx + 2, hy + 44), ImVec2(hx + 30, hy + 44), ImVec2(hx + 16, hy - 2), Col(240, 70, 20, a));
            dl->AddTriangleFilled(ImVec2(hx + 8, hy + 44), ImVec2(hx + 24, hy + 44), ImVec2(hx + 16, hy + 14), Col(255, 200, 60, a));
        }
        Text(dl, 38.0f, ImVec2(hx + 44, hy - 4), Col(255, 210, 90, a), "KILLER INSTINCT");
        Text(dl, 20.0f, ImVec2(hx + 46, hy + 38), Col(200, 190, 225, a),
             L("Op\xc3\xa7\xc3\xb5""es do Xbox 360", "Xbox 360 options", "Opciones de Xbox 360", "Opzioni Xbox 360", "Options Xbox 360"));
        {
            const char* by = L("Port por Matherzin", "Port by Matherzin", "Port por Matherzin", "Port di Matherzin", "Portage par Matherzin");
            const ImVec2 bs = Measure(18.0f, by);
            Text(dl, 18.0f, ImVec2(p1.x - 36 - bs.x, hy + 42), Col(255, 140, 50, 0.9f * a), by);
        }
        dl->AddRectFilledMultiColor(ImVec2(p0.x + 30, p0.y + 94), ImVec2(p1.x - 30, p0.y + 97), Col(255, 110, 20, 0.95f * a),
                                    Col(255, 200, 60, 0.0f), Col(255, 200, 60, 0.0f), Col(255, 110, 20, 0.95f * a));

        // Tabs.
        float tx = p0.x + 92;
        const float ty = p0.y + 112;
        ShoulderGlyph(dl, ImVec2(p0.x + 54, ty + 18), "LB", a);
        for (int i = 0; i < (int)mTabs.size(); i++) {
            const ImVec2 ts = Measure(22.0f, mTabs[i].label());
            const ImVec2 t0(tx, ty), t1(tx + ts.x + 32, ty + 36);
            if (i == mTab) {
                mTabX = mTabX < 0 ? t0.x : Lerp(mTabX, t0.x, std::min(1.0f, dt * 16.0f));
                mTabW = mTabW < 0 ? (t1.x - t0.x) : Lerp(mTabW, t1.x - t0.x, std::min(1.0f, dt * 16.0f));
            }
            tx = t1.x + 6;
        }
        dl->AddRectFilled(ImVec2(mTabX, ty), ImVec2(mTabX + mTabW, ty + 36), Col(210, 70, 20, 0.92f * a), 18.0f);
        tx = p0.x + 92;
        for (int i = 0; i < (int)mTabs.size(); i++) {
            const char* label = mTabs[i].label();
            const ImVec2 ts = Measure(22.0f, label);
            Text(dl, 22.0f, ImVec2(tx + 16, ty + 18 - ts.y * 0.5f), i == mTab ? Col(255, 255, 255, a) : Col(190, 180, 215, a), label);
            tx += ts.x + 32 + 6;
        }
        ShoulderGlyph(dl, ImVec2(std::min(tx + 30, p1.x - 40), ty + 18), "RB", a);

        // Rows.
        std::vector<Item>& items = Items();
        const float listTop = p0.y + 166, listBottom = p1.y - 132;
        const float rowH = 44.0f;
        const float visible = listBottom - listTop;
        const float wanted = std::clamp(mRow * rowH - visible * 0.5f + rowH * 0.5f, 0.0f, std::max(0.0f, items.size() * rowH - visible));
        mScroll = Lerp(mScroll, wanted, std::min(1.0f, dt * 14.0f));
        const float selY = listTop + mRow * rowH - mScroll;
        mSelY = mSelY < 0 ? selY : Lerp(mSelY, selY, std::min(1.0f, dt * 20.0f));

        dl->PushClipRect(ImVec2(p0.x + 20, listTop - 2), ImVec2(p1.x - 20, listBottom + 2), true);
        {
            const ImVec2 b0(p0.x + 30, mSelY + 2), b1(p1.x - 30, mSelY + rowH - 2);
            dl->AddRectFilledMultiColor(b0, b1, Col(255, 90, 20, 0.4f * a), Col(255, 90, 20, 0.06f * a), Col(255, 90, 20, 0.06f * a),
                                        Col(255, 90, 20, 0.4f * a));
            dl->AddRectFilled(b0, ImVec2(b0.x + 5, b1.y), Col(255, 200, 60, a), 2.0f);
        }
        for (int i = 0; i < (int)items.size(); i++) {
            const Item& item = items[i];
            const float y = listTop + i * rowH - mScroll;
            if (y + rowH < listTop || y > listBottom) continue;
            const bool sel = i == mRow;
            const char* label = item.label();
            const ImVec2 ls = Measure(23.0f, label);
            const float cy = y + rowH * 0.5f;
            Text(dl, 23.0f, ImVec2(p0.x + 52, cy - ls.y * 0.5f), sel ? Col(255, 255, 255, a) : Col(225, 218, 240, a), label);

            const float right = p1.x - 52;
            if (item.kind == K_ACTION) {
                if (sel) ButtonGlyph(dl, ImVec2(right - 12, cy), 13.0f, "A", Col(60, 170, 70, 1.0f), a);
                continue;
            }
            if (item.kind == K_INFO) {
                const ImVec2 vs = Measure(22.0f, item.info);
                Text(dl, 22.0f, ImVec2(right - vs.x, cy - vs.y * 0.5f), Col(255, 200, 80, a), item.info);
                continue;
            }
            float vx;
            if (item.kind == K_BUTTON) {
                // The button in its own colours, or a dash for none.
                const int b = Get(item);
                const float gw = b == BTN_NONE ? Measure(22.0f, ValueText(item).c_str()).x : PadGlyph(dl, ImVec2(-1000, -1000), b, 0.0f);
                vx = right - gw - (sel ? 22 : 0);
                if (b == BTN_NONE) Text(dl, 22.0f, ImVec2(vx, cy - 13), sel ? Col(255, 210, 90, a) : Col(200, 190, 225, a), ValueText(item).c_str());
                else PadGlyph(dl, ImVec2(vx + gw * 0.5f, cy), b, a);
            } else {
                const std::string v = ValueText(item);
                const ImVec2 vs = Measure(22.0f, v.c_str());
                vx = right - vs.x - (sel ? 22 : 0);
                if (item.kind == K_PERCENT) {
                    const float frac = (float)Get(item) / (float)std::max(1, Count(item) - 1);
                    const float bw = 160.0f, bx = vx - (sel ? 40 : 18) - bw, by = cy - 4;
                    dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + 8), Col(70, 60, 90, a), 4.0f);
                    dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw * frac, by + 8), Col(255, 130, 40, a), 4.0f);
                }
                Text(dl, 22.0f, ImVec2(vx, cy - vs.y * 0.5f), sel ? Col(255, 210, 90, a) : Col(200, 190, 225, a), v.c_str());
            }
            if (sel) {
                dl->AddTriangleFilled(ImVec2(right - 10, cy - 7), ImVec2(right, cy), ImVec2(right - 10, cy + 7), Col(255, 170, 60, a));
                const float lx = vx - 22;
                dl->AddTriangleFilled(ImVec2(lx + 10, cy - 7), ImVec2(lx, cy), ImVec2(lx + 10, cy + 7), Col(255, 170, 60, a));
            }
        }
        dl->PopClipRect();

        if (items.size() * rowH > visible) {
            const float thumb = std::max(30.0f, visible * visible / (items.size() * rowH));
            const float t = mScroll / std::max(1.0f, items.size() * rowH - visible);
            const float sx = p1.x - 24;
            dl->AddRectFilled(ImVec2(sx, listTop), ImVec2(sx + 4, listBottom), Col(70, 60, 90, a), 2.0f);
            dl->AddRectFilled(ImVec2(sx, listTop + (visible - thumb) * t), ImVec2(sx + 4, listTop + (visible - thumb) * t + thumb),
                              Col(255, 130, 40, a), 2.0f);
        }

        // The selected row's description.
        dl->AddLine(ImVec2(p0.x + 30, p1.y - 122), ImVec2(p1.x - 30, p1.y - 122), Col(255, 130, 40, 0.25f * a), 1.0f);
        if (items[mRow].desc) {
            const char* desc = items[mRow].desc();
            if (desc && *desc) dl->AddText(sFont, 20.0f, ImVec2(p0.x + 40, p1.y - 110), Col(215, 208, 232, a), desc, nullptr, pw - 80.0f);
        }

        // Button hints.
        float hxp = p0.x + 40;
        const float hyp = p1.y - 36;
        const ImU32 hint = Col(235, 230, 245, a);
        ButtonGlyph(dl, ImVec2(hxp + 13, hyp), 13.0f, "A", Col(60, 170, 70, 1.0f), a);
        hxp += 34 + Text(dl, 20.0f, ImVec2(hxp + 32, hyp - 12), hint, L("Mudar", "Change", "Cambiar", "Cambia", "Changer")) + 28;
        ButtonGlyph(dl, ImVec2(hxp + 13, hyp), 13.0f, "B", Col(200, 50, 50, 1.0f), a);
        hxp += 34 + Text(dl, 20.0f, ImVec2(hxp + 32, hyp - 12), hint,
                         mInGame ? L("Voltar ao jogo", "Back to the game", "Volver al juego", "Torna al gioco", "Retour au jeu")
                                 : L("Voltar", "Back", "Volver", "Indietro", "Retour")) + 28;
        ShoulderGlyph(dl, ImVec2(hxp + 22, hyp), "LB", a);
        ShoulderGlyph(dl, ImVec2(hxp + 70, hyp), "RB", a);
        Text(dl, 20.0f, ImVec2(hxp + 98, hyp - 12), hint, L("Abas", "Tabs", "Pesta\xc3\xb1""as", "Schede", "Onglets"));

        if (mConfirm) DrawConfirm(dl, a);
    }

    void DrawConfirm(ImDrawList* dl, float a) {
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(1280, 720), Col(0, 0, 0, 0.5f * a));
        const ImVec2 c0(430, 270), c1(850, 450);
        dl->AddRectFilledMultiColor(c0, c1, Col(56, 44, 78, a), Col(56, 44, 78, a), Col(20, 14, 30, a), Col(20, 14, 30, a));
        dl->AddRect(c0, c1, Col(255, 120, 30, 0.8f * a), 14.0f, 0, 2.0f);
        const char* title = Items()[mRow].label();
        const ImVec2 ts = Measure(26.0f, title);
        Text(dl, 26.0f, ImVec2(640 - ts.x * 0.5f, 296), Col(255, 210, 90, a), title);
        const char* q = L("Tem certeza?", "Are you sure?", "\xc2\xbfSeguro?", "Sei sicuro?", "Vous \xc3\xaates s\xc3\xbbr ?");
        const ImVec2 qs = Measure(22.0f, q);
        Text(dl, 22.0f, ImVec2(640 - qs.x * 0.5f, 340), Col(235, 230, 245, a), q);
        for (int i = 0; i < 2; i++) {
            const bool yes = i == 0;
            const char* s = yes ? L("Sim", "Yes", "S\xc3\xad", "S\xc3\xac", "Oui") : L("N\xc3\xa3o", "No", "No", "No", "Non");
            const ImVec2 b0(yes ? 500 : 660, 390), b1(yes ? 620 : 780, 430);
            dl->AddRectFilled(b0, b1, yes == mConfirmYes ? Col(210, 70, 20, a) : Col(70, 60, 90, a), 10.0f);
            const ImVec2 ss = Measure(22.0f, s);
            Text(dl, 22.0f, ImVec2((b0.x + b1.x) * 0.5f - ss.x * 0.5f, 410 - ss.y * 0.5f), Col(255, 255, 255, a), s);
        }
    }

    PadReader mPad;
    std::vector<Tab> mTabs;
    bool mInGame = false, mConfirm = false, mConfirmYes = false;
    int mTab = 0, mRow = 0;
    float mFade = 0.0f, mScroll = 0.0f, mSelY = -1.0f, mTabX = -1.0f, mTabW = -1.0f;
};

Menu sMenu;
bool sReady = false;
std::chrono::steady_clock::time_point sLast;

// ------------------------------------------------------------------------------------------------ Dear ImGui into Xenos

struct UiVertex {
    float x, y;
    float u, v;
    uint32_t color;
};
static_assert(sizeof(UiVertex) == sizeof(ImDrawVert), "ImDrawVert");

const XsdkVertexElement kUiLayout[] = {
    { .usage = XSDK_USAGE_POSITION, .usage_index = 0, .format = XSDK_VERTEX_FLOAT2, .stream = 0, .offset_bytes = 0 },
    { .usage = XSDK_USAGE_TEXCOORD, .usage_index = 0, .format = XSDK_VERTEX_FLOAT2, .stream = 0, .offset_bytes = 8 },
    { .usage = XSDK_USAGE_COLOR, .usage_index = 0, .format = XSDK_VERTEX_UBYTE4N, .stream = 0, .offset_bytes = 16 },
};

constexpr uint32_t kRingBytes = 2u << 20;
XsdkShader sVs, sPs;
XsdkBlendState sBlend;
XsdkSamplerState sSampler;
XsdkTexture sAtlas, sWhite, sLogo;
bool sHaveAtlas = false, sGpuOk = false;
volatile uint32_t* sRing = nullptr;
uint32_t sRingAt = 0;

void WriteWords(volatile uint32_t* dst, const void* src, uint32_t bytes) {
    const uint8_t* s = static_cast<const uint8_t*>(src);
    for (uint32_t i = 0; i < bytes / 4; i++) {
        uint32_t w;
        memcpy(&w, s + i * 4, 4);
        dst[i] = w;
    }
}

volatile uint32_t* Space(uint32_t bytes, uint32_t* address) {
    bytes = (bytes + 63) & ~63u;
    if (!sRing || bytes > kRingBytes || sRingAt + bytes > kRingBytes) return nullptr;
    volatile uint32_t* mem = sRing + sRingAt / 4;
    *address = xsdk_gpu_address(mem);
    sRingAt += bytes;
    return mem;
}

bool MakeTexture(XsdkTexture* tex, const uint8_t* rgba, int w, int h) {
    if (!NT_SUCCESS(xsdk_texture_create(tex, XSDK_FORMAT_R8G8B8A8, (uint32_t)w, (uint32_t)h, 1, false))) return false;
    xsdk_texture_upload(tex, 0, rgba, (uint32_t)w * 4);
    xsdk_gpu_invalidate(tex->address, tex->size_bytes);
    return true;
}

// Dear ImGui's font atlas into Xenos: Alpha8, made white with the glyphs' coverage in alpha, bytes R G B A.
void UpdateTextures(ImDrawData* data) {
    if (!data->Textures) return;
    for (ImTextureData* tex : *data->Textures) {
        if (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates) {
            std::vector<uint8_t> rgba((size_t)tex->Width * tex->Height * 4);
            const uint8_t* src = (const uint8_t*)tex->GetPixels();
            for (size_t i = 0; i < (size_t)tex->Width * tex->Height; i++) {
                rgba[i * 4 + 0] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = 255;
                rgba[i * 4 + 3] = tex->Format == ImTextureFormat_Alpha8 ? src[i] : src[i * 4 + 3];
            }
            if (sHaveAtlas) {
                xsdk_gpu_wait(xsdk_gpu_fence(), 1000);
                xsdk_texture_free(&sAtlas);
            }
            sHaveAtlas = MakeTexture(&sAtlas, rgba.data(), tex->Width, tex->Height);
            tex->SetTexID((ImTextureID)1);
            tex->SetStatus(ImTextureStatus_OK);
        } else if (tex->Status == ImTextureStatus_WantDestroy) {
            tex->SetTexID(ImTextureID_Invalid);
            tex->SetStatus(ImTextureStatus_Destroyed);
        }
    }
}

void RenderDrawData(ImDrawData* data) {
    UpdateTextures(data);
    if (!sGpuOk) return;
    // The menu's frames are few and the game is stopped: the ring is reused once the GPU is done with the last.
    xsdk_gpu_wait(xsdk_gpu_fence(), 100);
    sRingAt = 0;
    const float push[8] = { 2.0f / 1280.0f, -2.0f / 720.0f, -1.0f, 1.0f, 0, 0, 0, 0 };
    xsdk_gpu_set_shaders(&sVs, &sPs);
    xsdk_built_shader_set_literals(&ui_vert);
    xsdk_built_shader_set_literals(&ui_frag);
    xsdk_gpu_set_vertex_constants(UI_VERT_PUSH, push, UI_VERT_PUSH_REGISTERS);
    xsdk_gpu_set_blend(&sBlend);
    for (int n = 0; n < data->CmdListsCount; n++) {
        const ImDrawList* list = data->CmdLists[n];
        const uint32_t vbytes = (uint32_t)list->VtxBuffer.Size * sizeof(ImDrawVert);
        uint32_t vaddr;
        volatile uint32_t* vmem = Space(vbytes, &vaddr);
        const uint32_t ibytes = ((uint32_t)list->IdxBuffer.Size * 2 + 3) & ~3u;
        uint32_t iaddr;
        volatile uint32_t* imem = Space(ibytes, &iaddr);
        if (!vmem || !imem) break;
        WriteWords(vmem, list->VtxBuffer.Data, vbytes);
        std::vector<uint16_t> idx(list->IdxBuffer.Data, list->IdxBuffer.Data + list->IdxBuffer.Size);
        idx.resize(ibytes / 2, 0);
        WriteWords(imem, idx.data(), ibytes);
        xsdk_gpu_invalidate(vaddr, vbytes);
        xsdk_gpu_invalidate(iaddr, ibytes);
        for (const ImDrawCmd& cmd : list->CmdBuffer) {
            if (cmd.UserCallback || cmd.ElemCount == 0) continue;
            const int x0 = (int)std::max(cmd.ClipRect.x, 0.0f), y0 = (int)std::max(cmd.ClipRect.y, 0.0f);
            const int x1 = (int)std::min(cmd.ClipRect.z, 1280.0f), y1 = (int)std::min(cmd.ClipRect.w, 720.0f);
            if (x1 <= x0 || y1 <= y0) continue;
            xsdk_gpu_set_scissor((uint32_t)x0, (uint32_t)y0, (uint32_t)(x1 - x0), (uint32_t)(y1 - y0));
            const ImTextureID id = cmd.GetTexID();
            xsdk_gpu_set_texture(UI_FRAG_SAMPLER_0_0, id == 2 && sLogoW ? &sLogo : id && sHaveAtlas ? &sAtlas : &sWhite, &sSampler);
            xsdk_gpu_set_vertices(0, vaddr + cmd.VtxOffset * sizeof(ImDrawVert), vbytes - cmd.VtxOffset * sizeof(ImDrawVert));
            xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, iaddr + cmd.IdxOffset * 2, cmd.ElemCount, false);
        }
    }
    xsdk_gpu_set_scissor(0, 0, 1280, 720);
}

} // namespace

extern "C" {

void ki_ui_init(void) {
    if (sReady) return;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(1280.0f, 720.0f);
    io.BackendRendererName = "ki360-xenos";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    io.Fonts->TexDesiredFormat = ImTextureFormat_Alpha8;
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    cfg.OversampleV = 1;
    // Roboto Medium (Apache License 2.0, from Dear ImGui's misc/fonts)
    sFont = io.Fonts->AddFontFromMemoryCompressedBase85TTF(ki360_roboto_compressed_data_base85, 30.0f, &cfg);

    NTSTATUS s = xsdk_shader_load(&sVs, ui_vert.container, ui_vert.container_bytes);
    const uint32_t stride = sizeof(UiVertex);
    if (NT_SUCCESS(s)) s = xsdk_shader_set_vertex_layout(&sVs, kUiLayout, 3, &stride);
    if (NT_SUCCESS(s)) s = xsdk_shader_load(&sPs, ui_frag.container, ui_frag.container_bytes);
    const uint8_t white[4 * 4 * 4] = { 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
                                       255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
                                       255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
                                       255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 };
    if (NT_SUCCESS(s) && !MakeTexture(&sWhite, white, 4, 4)) s = (NTSTATUS)0xC0000017L;
    sRing = NT_SUCCESS(s) ? (volatile uint32_t*)xsdk_gpu_alloc(kRingBytes) : nullptr;
    const XsdkBlend alpha = { XSDK_BLEND_SRC_ALPHA, XSDK_BLEND_ONE_MINUS_SRC_ALPHA, XSDK_BLEND_OP_ADD, XSDK_BLEND_ONE,
                              XSDK_BLEND_ONE_MINUS_SRC_ALPHA, XSDK_BLEND_OP_ADD, XSDK_WRITE_ALL, false };
    xsdk_gpu_blend_state(&sBlend, &alpha);
    const XsdkSampler ui = { .mag_filter = XSDK_FILTER_LINEAR, .min_filter = XSDK_FILTER_LINEAR, .mip_filter = XSDK_FILTER_POINT,
                             .address_u = XSDK_ADDRESS_CLAMP, .address_v = XSDK_ADDRESS_CLAMP };
    xsdk_texture_sampler_state(&sSampler, &ui);
    sGpuOk = NT_SUCCESS(s) && sRing;
    // The logo: two big-endian 16-bit words, width and height, then bytes R G B A (tools/make_logo.py).
    if (FILE* f = fopen("game:\ki_logo.bin", "rb")) {
        uint8_t head[4];
        if (fread(head, 1, 4, f) == 4) {
            const int w = head[0] << 8 | head[1], h = head[2] << 8 | head[3];
            std::vector<uint8_t> px((size_t)w * h * 4);
            if (w > 0 && h > 0 && w <= 1024 && h <= 1024 && fread(px.data(), 1, px.size(), f) == px.size() &&
                MakeTexture(&sLogo, px.data(), w, h)) {
                sLogoW = w;
                sLogoH = h;
            }
        }
        fclose(f);
    }
    if (!sGpuOk) xsdk_log_write("ki360 menu: the GPU side failed (0x%08X)", (unsigned)s);
    sReady = true;
    xsdk_log_write("ki360 menu: ready");
}

void ki_ui_open(int in_game) {
    ki_ui_init();
    sMenu.Open(in_game != 0);
    sLast = std::chrono::steady_clock::now();
}

int ki_ui_frame(unsigned dirs, unsigned buttons) {
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::clamp(std::chrono::duration<float>(now - sLast).count(), 0.0001f, 0.1f);
    sLast = now;
    ImGuiIO& io = ImGui::GetIO();
    io.DeltaTime = dt;
    ImGui::NewFrame();
    const int r = sMenu.Frame(dirs, buttons, dt);
    ImGui::Render();
    RenderDrawData(ImGui::GetDrawData());
    return r;
}

} // extern "C"
