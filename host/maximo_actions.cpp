#include "maximo_actions.hpp"

#include "maximo_menu_mouse.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <atomic>
#include <string>
#include <string_view>

namespace ps2::ipu {
bool movie_active();
}

namespace maximo::actions {
namespace {

// SLES_517.59 PAL
constexpr std::uint32_t kPlayerPointer = 0x0032bfac;
constexpr std::uint32_t kCutScene = 0x00313770 + 0x8720;  // MaximoMain: a cut scene is on (a byte)
constexpr std::uint32_t kHeld = 432, kPressed = 434, kAction = 608, kFrozen = 619;  // Player; kFrozen: a cut camera holds the player
constexpr std::uint32_t kShop = 45, kTalkA = 58, kTalkB = 61, kGun = 62;
constexpr unsigned kSquare = 0x8000, kAttacks = 0xB000;  // Square, Circle, Triangle: PlingCheck takes any of them for a conversation

std::atomic<Source> g_source{Source::pad};
std::uint16_t g_pressed = 0;
bool g_hidden = false;
constexpr std::uint64_t kStoppedFrames = 6;  // more than a slow frame
std::atomic<std::uint64_t> g_player_ran{0};  // the frame of the last Player::Execute
std::atomic<KeyName> g_key_name{nullptr};

// The text table, {text, ...} of 12 bytes, and its size. The entries of menus, where Cross confirms and Triangle goes back; in the
// others (hints, abilities) they jump and strike. The game asks for its texts by number, so the numbers hold for its five languages.
constexpr std::uint32_t kTextCount = 0x0034558c, kTexts = kTextCount + 4;
constexpr int kMenuTexts[] = {31, 38, 45, 50, 52, 63, 71, 72, 75, 77, 78, 80, 81, 213, 214, 269, 276, 597, 601, 602, 604, 623, 659, 671, 675};

bool menu_text(std::uint32_t text) {
    const auto table = ps2::ld32(kTexts), count = std::min(ps2::ld32(kTextCount), 4096u);
    if (table > ps2::kRamSize - 4096 * 12) return false;
    return std::any_of(std::begin(kMenuTexts), std::end(kMenuTexts),
                       [&](unsigned i) { return i < count && ps2::ld32(table + i * 12) == text; });
}

struct SaveText { unsigned line; const char *text[5]; };
constexpr SaveText kSaveTexts[] = {
#include "maximo_save_texts.inc"
};
// The Brazilian fan translation (it takes Spanish's place). Its font draws the a with a tilde where the disc has the one with two dots.
struct PortugueseText { unsigned line; const char *text; };
constexpr PortugueseText kPortugueseTexts[] = {
    {16, "Nenhum arquivo de save neste PC."}, {17, "Você pode jogar, mas o jogo näo será salvo."}, {18, " "},
    {20, "Ainda näo há um arquivo"}, {21, "de save neste PC."}, {23, "Näo há jogos salvos neste PC."}, {24, " "},
    {26, "Os jogos salvos neste PC"}, {27, "podem estar corrompidos."}, {29, "Os jogos salvos neste PC"}, {30, "podem estar corrompidos."},
    {33, "Ainda näo há um arquivo"}, {34, "de save neste PC."}, {35, "Criar um novo arquivo de save?"},
    {38, "Aperte o botäo ~\\ ; para continuar."}, {39, "Criando o arquivo de save..."}, {40, "Näo feche o jogo."}, {41, " "},
    {42, "Arquivo de save näo criado."}, {43, "Ainda näo há um arquivo"}, {44, "de save neste PC."}, {46, "Arquivo de save criado."},
    {47, "Näo há espaço livre suficiente"}, {48, "no arquivo de save deste PC."}, {49, " "}, {51, "Nenhum arquivo de save neste PC."}, {52, " "},
    {54, "Näo há espaço livre suficiente"}, {55, "no arquivo de save deste PC."}, {56, " "},
    {58, "Salvando o jogo..."}, {59, "Näo feche o jogo."}, {60, " "}, {62, "Erro ao criar o arquivo de save!"},
    {67, "Carregando o jogo..."}, {68, "Näo feche o jogo."}, {69, " "}, {73, "Näo há jogos salvos neste PC."}, {74, " "}};

std::string game_string(std::uint32_t at, std::size_t longest) {
    std::string out;
    for (; out.size() <= longest && at < ps2::kRamSize; ++at) {
        const char c = static_cast<char>(ps2::ld8(at));
        if (!c) break;
        out += c;
    }
    return out;
}

// The language of the disc's texts, by its own "saving" line: 0 to 4 as in SaveText, kPortuguese, or -1 (another translation).
constexpr int kPortuguese = 5;
int text_language() {
    constexpr unsigned kSaving = 58;
    constexpr const char *kSavingStarts[] = {"Saving Data.", "Sauvegarde des donn", "Daten werden gespeichert.", "Guardando los datos.", "Salvataggio dei dati"};
    const auto table = ps2::ld32(kTexts);
    if (ps2::ld32(kTextCount) < 89 || table > ps2::kRamSize - 4096 * 12) return -1;
    const auto saving = game_string(ps2::ld32(table + kSaving * 12), 64);
    for (int i = 0; i < 5; ++i)
        if (saving.starts_with(kSavingStarts[i])) return i;
    return saving.starts_with("Salvando. N\xE4o remova") ? kPortuguese : -1;
}

// The PC's words for a line about the memory card (UTF-8), or nullptr. An unknown translation keeps all its texts.
const char *save_text(std::uint32_t text) {
    const int language = text_language();
    const auto table = ps2::ld32(kTexts);
    if (language >= 0 && language < kPortuguese)
        for (const auto &t : kSaveTexts)
            if (t.text[language] && ps2::ld32(table + t.line * 12) == text) return t.text[language];
    if (language == kPortuguese)
        for (const auto &t : kPortugueseTexts)
            if (ps2::ld32(table + t.line * 12) == text) return t.text;
    return nullptr;
}

std::string latin1(std::string_view utf8) {  // the game's own encoding; the texts above only use letters it has
    std::string out;
    for (std::size_t i = 0; i < utf8.size(); ++i) {
        const auto c = static_cast<unsigned char>(utf8[i]);
        out += static_cast<char>(c < 0x80 ? c : ((c & 3) << 6) | (static_cast<unsigned char>(utf8[++i]) & 0x3F));
    }
    return out;
}

}  // namespace

const char *pause_text(int line) {  // Latin-1, as the game's own texts
    constexpr const char *kPause[][3] = {{"Save Game", "Load Game", "Exit to Menu"},
                                         {"Sauvegarder", "Charger une partie", "Retour au menu"},
                                         {"Spiel speichern", "Spiel laden", "Zum Hauptmen\xFC"},
                                         {"Guardar partida", "Cargar partida", "Salir al men\xFA"},
                                         {"Salva partita", "Carica partita", "Torna al menu"},
                                         {"Salvar jogo", "Carregar jogo", "Sair para o menu"}};
    return kPause[std::max(text_language(), 0)][line];
}

const char *room_text() {
    constexpr const char *kRoom[] = {"MODEL ROOM", "SALLE DES MODELES", "MODELLRAUM", "SALA DE MODELOS", "SALA DEI MODELLI", "SALA DE MODELOS"};
    return kRoom[std::max(text_language(), 0)];
}

const char *exit_text() {
    constexpr const char *kExit[] = {"EXIT GAME", "QUITTER LE JEU", "SPIEL BEENDEN", "SALIR DEL JUEGO", "ESCI DAL GIOCO", "SAIR DO JOGO"};
    return kExit[std::max(text_language(), 0)];
}

Moment moment() {
    if (ps2::ipu::movie_active()) return Moment::scene;
    if (!pal_menus()) return Moment::play;
    // A pause, a menu or a hint box stops Player::Execute. (The number at 0x00345490 cannot tell: it counts the texts on the screen,
    // and some come up in play.)
    const bool stopped = ps2::frames_run() - g_player_ran.load(std::memory_order_relaxed) > kStoppedFrames;
    if (stopped && menu_mouse().active()) return Moment::menu;
    if (ps2::ld8(kCutScene)) return Moment::scene;
    const auto player = ps2::ld32(kPlayerPointer);
    if (stopped || player < 0x00500000 || player > ps2::kRamSize - 1024 || (player & 3)) return Moment::screen;
    if (ps2::ld8(player + kFrozen)) return Moment::scene;
    switch (ps2::ld32(player + kAction)) {
    case kShop: case kTalkA: case kTalkB: return Moment::talk;
    case kGun: return Moment::gun;
    default: return Moment::play;
    }
}

void pressed_by(Source source) { g_source.store(source, std::memory_order_relaxed); }

void before_interaction(std::uint32_t player) {
    g_player_ran.store(ps2::frames_run(), std::memory_order_relaxed);
    g_hidden = g_source.load(std::memory_order_relaxed) == Source::attack_key;
    if (!g_hidden) return;
    g_pressed = ps2::ld16(player + kPressed);
    ps2::st16(player + kPressed, static_cast<std::uint16_t>(g_pressed & ~kAttacks));
}

void after_interaction(std::uint32_t player) {
    if (g_hidden) ps2::st16(player + kPressed, g_pressed);
    g_hidden = false;
    if (g_source.load(std::memory_order_relaxed) != Source::interact_key) return;
    for (const auto at : {kHeld, kPressed}) ps2::st16(player + at, static_cast<std::uint16_t>(ps2::ld16(player + at) & ~kSquare));
}

void show_keys(KeyName name) { g_key_name.store(name, std::memory_order_relaxed); }

void name_keys(std::uint32_t &text, std::uint32_t sp) {
    const auto name = g_key_name.load(std::memory_order_relaxed);
    if (!pal_menus()) return;
    constexpr std::uint32_t kBelow = 4096, kLongest = 255;  // free stack, under what the constructor and its callees use
    if (text > ps2::kRamSize - 1024 || sp > ps2::kRamSize || sp < 0x00100000 + kBelow) return;
    const std::string original = game_string(text, kLongest);
    const char *const pc = save_text(text);
    const std::string from = pc ? latin1(pc) : original;
    std::string to;
    // where the game's font keeps its pictures of buttons, and the two it writes in full, in every language
    constexpr struct { std::string_view mark; unsigned button; } kMarks[] = {
        {"\\", 0x4000}, {"^", 0x1000}, {"]", 0x8000}, {"[", 0x2000}, {"#", 0x400}, {"{", 0x800}, {"$", 0x100}, {"|", 0x200}, {"START", 8}, {"SELECT", 1},
        // the left stick, where a line has its whole name
        {"the left analog stick", kStick}, {"the stick", kStick}, {"le joystick analogique", kStick}, {"joystick analogique", kStick},
        {"le joystick gauche", kStick}, {"den Analog-Stick", kStick}, {"Analog-Stick", kStick}, {"den linken Stick", kStick}, {"den Stick", kStick},
        {"el joystick anal\xF3gico izquierdo", kStick}, {"el joystick anal\xF3gico", kStick}, {"la levetta analogica", kStick},
        {"la levetta sinistra", kStick}, {"levetta direzionale", kStick}, {"la levetta", kStick}};
    const bool menu = menu_text(text);
    for (std::size_t i = 0; i < from.size();) {
        const auto mark = std::find_if(std::begin(kMarks), std::end(kMarks), [&](const auto &m) { return from.compare(i, m.mark.size(), m.mark) == 0; });
        const auto key = !name || mark == std::end(kMarks) ? std::string() : name(mark->button, menu);
        if (key.empty()) to += from[i++];
        else to += key, i += mark->mark.size();
    }
    if (to == original) return;
    constexpr std::size_t kLine = 42;  // letters across the box of the inventory
    const auto shorten = [&](std::string_view what, std::string_view with) {
        for (std::size_t at; to.size() > kLine && (at = to.find(what)) != std::string::npos;) to.replace(at, what.size(), with);
    };
    shorten("  ", " ");
    shorten("Mouse ", "M");
    shorten("Space Space", "Space x2");
    if (to.size() > kLongest) return;
    text = (sp - kBelow) & ~15u;
    for (std::size_t i = 0; i <= to.size(); ++i) ps2::st8(text + static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(to.c_str()[i]));
}

}  // namespace maximo::actions
