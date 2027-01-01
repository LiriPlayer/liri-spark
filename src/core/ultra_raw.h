#pragma once
// 24.12.2026 (Nachtauftrag N2/N4): rohe Finger fuer Bildschirme, die selbst schieben, spulen und
// zoomen (Video, Ausschnitt). Solange ultraRawMode an ist, macht der Eingabe-Task aus Beruehrungen
// weder Tipp noch Wischen, sondern liefert nur die Fingerpunkte (max. 2, CST9217).
// Warteschlange statt letzter Stand: ein Videobild braucht bis 230 ms, ein Tipp nur ~80 ms - mit
// dem letzten Stand ging er verloren (am Geraet gemessen, S12c). Bewegungen werden zusammengefasst,
// Aufsetzen und Loslassen nie.
// Ausfall: Finger liegt beim Umschalten noch auf -> wird bis zum Loslassen ignoriert.
#include <stdint.h>
struct UltraRawEvent {
    uint8_t n;               // 0 = kein Finger
    bool move;               // gleiche Fingerzahl wie im Ereignis davor
    int16_t x[2], y[2];
    uint32_t at;             // ms der Messung (E9: ein Bild dauert ~140 ms, die Abholzeit ist zu ungenau)
};
bool ultraRawPop(UltraRawEvent &e); // naechstes Ereignis, false = nichts Neues
extern volatile bool ultraRawMode;
extern volatile int ultraTouch2X, ultraTouch2Y; // zweiter Finger der letzten Messung
extern volatile uint8_t ultraTouchN;            // Anzahl Finger der letzten Messung
