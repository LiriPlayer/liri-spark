#include "GpsMenu.h"
#include "core/display.h"
#include "core/settings.h"
#include "core/utils.h"
#if __has_include(<ultra_ui.h>)
#include "core/ultra_menu_state.h"
#endif
#include "modules/gps/gps_tracker.h"
#include "modules/gps/wardriving.h"
#include <math.h>

void GpsMenu::optionsMenu() {
#if __has_include(<ultra_ui.h>)
    // S21 · Tracker · Tracks · Wardriving › · Wardriving-Dateien · Einstellungen › (baud rate only there)
    options = {{"GPS Tracker", [=]() { GPSTracker(); }}, {"Wardriving", [this]() { wardrivingMenu(); }}};
    { extern void ultraModuleExtras(const char *, std::vector<Option> &); ultraModuleExtras("GPS", options); }
    std::swap(options[1], options[2]);         // the tracks next to the tracker
    options.push_back({"Einstellungen", [this]() { configMenu(); }});
    returnToMenu = false; // was set by addOptionToMainMenu(); no English "Main Menu" row here
    { extern void ultraStayInMenu(const char *); ultraStayInMenu("GPS"); }
    return;
#endif
    options = {
        {"Wardriving",  [this]() { wardrivingMenu(); }},
#if !defined(LITE_VERSION)
        {"GPS Tracker", [=]() { GPSTracker(); }       },
#endif
        {"Config",      [this]() { configMenu(); }    },
    };
    addOptionToMainMenu();

    String txt = "GPS (" + String(bruceConfigPins.gpsBaudrate) + " bps)";
    loopOptions(options, MENU_TYPE_SUBMENU, txt.c_str());
}

void GpsMenu::wardrivingMenu() {
    options = {
        {"Scan WiFi Networks", []() { Wardriving(true, false); }},
        {"Scan BLE Devices",   []() { Wardriving(false, true); }},
        {"Scan Both",          []() { Wardriving(true, true); } },
#if !__has_include(<ultra_ui.h>) // the footer goes back; this row opened the parent a second time
        {"Back",               [this]() { optionsMenu(); }      },
#endif
    };

#if __has_include(<ultra_ui.h>)
    { extern void ultraStayInMenu(const char *); ultraStayInMenu("Wardriving"); }
#else
    loopOptions(options, MENU_TYPE_SUBMENU, "Wardriving");
#endif
}
void GpsMenu::configMenu() {
#if __has_include(<ultra_ui.h>)
    int index = 0;
    while (!(returnToMenu && ultraUnwind()) && !ultraStopping()) { // M5: Back from a value returns here
        std::vector<Option> o = {
            {"Baudrate: " + String(bruceConfigPins.gpsBaudrate), setGpsBaudrateMenu},
            {"GPS Pins", [=]() { setUARTPinsMenu(bruceConfigPins.gps_bus); }},
        };
        ultraChildBack = false;
        index = loopOptions(o, MENU_TYPE_SUBMENU, "GPS Config", index);
        if (index < 0) break;
    }
    return;
#endif
    options = {
#if !__has_include(<ultra_ui.h>)
        {"Baudrate", setGpsBaudrateMenu                                 },
#endif
        {"GPS Pins", [=]() { setUARTPinsMenu(bruceConfigPins.gps_bus); }},
#if !__has_include(<ultra_ui.h>) // the footer goes back; this row opened the parent a second time
        {"Back",     [this]() { optionsMenu(); }                        },
#endif
    };

    loopOptions(options, MENU_TYPE_SUBMENU, "GPS Config");
}

void GpsMenu::drawIcon(float scale) {
    clearIconArea();
    int radius = scale * 18;
    if (radius % 2 != 0) radius++;

    int tangentX = sqrt(radius * radius - (radius / 2 * radius / 2));
    int32_t tangentY = radius / 2;

    tft.fillCircle(iconCenterX, iconCenterY - radius / 2, radius, bruceConfig.priColor);
    tft.fillTriangle(
        iconCenterX - tangentX,
        iconCenterY - radius / 2 + tangentY,
        iconCenterX + tangentX,
        iconCenterY - radius / 2 + tangentY,
        iconCenterX,
        iconCenterY + 1.5 * radius,
        bruceConfig.priColor
    );
    tft.fillCircle(iconCenterX, iconCenterY - radius / 2, radius / 2, bruceConfig.bgColor);

    tft.drawEllipse(iconCenterX, iconCenterY + 1.5 * radius, 1.5 * radius, radius / 2, bruceConfig.priColor);
}
