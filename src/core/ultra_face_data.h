/* Erzeugt von gen_face.py - Deklarationen zu ultra_face_data.inc (nur ultra_face.cpp bindet die Daten ein). */
#pragma once
namespace UltraFaceData {
using namespace UltraFaceTypes;
extern const uint8_t rle[312315];
extern const Font fonts[17];
extern const Digits digits[4][2];
extern const G *const icons;
extern const char *const iconName[];
extern const uint8_t iconSize[];
static const uint16_t iconCount = 320;
enum MenuFont { MF_TITLE_H = 9, MF_PARENT_H = 10, MF_TILE_H = 6, MF_FOOT_H = 5, MF_STAT = 11, MF_TITLE_Q = 12, MF_PARENT_Q = 13, MF_TILE_Q = 8, MF_FOOT_Q = 1, MF_VALUE = 2, MF_THEME = 1, MF_THEME_Q = 14, MF_SMALL_Q = 15, MF_DIM_Q = 16 };
extern const El *const layouts[2][5][4];
}
