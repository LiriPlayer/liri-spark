#pragma once
// FB3-Backend (Claude 31.12.2026): Datenmodell + Katalog + Senden + Verwalten der
// Fernbedienungen. Die Oberflaeche (ultra_remote_ui.inc) ruft nur diese Schnittstelle.
// Die Definitionen stehen in ultra_remote_impl.inc (gleiche Monolith-TU, nach dem Finder
// eingebunden), weil Senden/Finder/withRadio dort static in der TU liegen.
//
// FB6 (1.1.2027): Anlernen vom Original (learn...), reiner Empfang, Technik in ultra_learn.inc.
#include <Arduino.h>
#include <functional>
#include <vector>

namespace UltraRemote {
// Reines Aggregat (keine eigenen Konstruktoren) -- die UI nutzt Btn{name,"","",false,false,1}.
struct Btn {
    String name;
    String glyph;
    String sub;
    bool playable = false;
    bool rolling = false;
    uint8_t repeat = 1; // FB2 metadata only. Holding controls repetition.
};
struct Remote {
    String id;
    String name;
    String glyph;
    String cat;
    bool builtin = false;
    std::vector<Btn> btn;
    bool recovered = false;
};

// Listen nur bei geaenderter revision() neu holen, nicht je Zeichnung.
uint32_t revision();
void reload();
bool loadWarning();
size_t modelCount(const String &cat);
void releaseCatalog();
const std::vector<Remote> &mine();                  // eigene (editierbar), bis zum Loeschen oder Neuladen
const std::vector<String> &catalogCats();           // "Fertige" Kategorien (Beschriftung)
std::vector<Remote> catalogList(const String &cat); // Modelle einer Kategorie (aus dem offenen Katalog)

// Senden / Spielen. nullptr = ok, sonst Fehlertext. Band/Stopp/Funk-belegt im Sendeweg.
const char *send(const Remote &r, int i);
void hold(const Remote &r, int i, bool down);       // gedrueckt halten = wiederholen

// Eigene bearbeiten (jede Aenderung sofort auf SD, .bak). Zeiger von create/copyFromCatalog
// gelten bis remove/reload. In der UI nur Arbeitskopien bearbeiten.
Remote *create(const String &name, const String &tmpl);
bool rename(Remote &r, const String &name);
bool save(Remote &r);                               // schreibt ueber die ID zurueck
bool remove(const String &id);
Remote *copyFromCatalog(const Remote &builtin);     // "Zu meinen"

// Anlernen einer Taste. learnStart -> learnListen(view) bis learnPoll().done -> learnTest/learnKeep/learnRetry.
// view zeichnet einen Bildschirm und liefert dessen Auswahl, dabei learnTick() als chooseTick verwenden.
// learnListen kehrt zurueck bei Auswahl, Treffer oder Pause; learnFailed = Funk/Speicher (Hinweis kam schon).
#define ULTRA_REMOTE_LEARN_TEST
struct Learn {
    const char *step = nullptr;
    bool done = false;
    bool rolling = false;
    bool dup = false;
    int rssi = 0;
    bool paused = false;                            // 3 min ohne Signal: Funk aus, learnRetry() sucht weiter
};
constexpr int learnFailed = -100;
bool learnStart(Remote &r, int i);
int learnListen(const std::function<int()> &view);
bool learnTick();                                   // true = Anzeige neu (learnPoll() hat sich geaendert)
Learn learnPoll();
const char *learnTest();                            // sendet die neue Aufnahme, nullptr = ok
bool learnKeep();
bool learnRetry();
void learnCancel();

const std::vector<String> &templates();             // Vorlagen
bool usb(const String &what);                       // Serial-Haken fuer Claudes USB-Tests
} // namespace UltraRemote
