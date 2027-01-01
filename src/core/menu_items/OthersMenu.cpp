#include "OthersMenu.h"

#include "core/display.h"
#include "core/utils.h"
#if __has_include(<ultra_ui.h>)
#include "core/ultra_menu_state.h"
#endif
#include "modules/badusb_ble/ducky_typer.h"
#include "modules/bjs_interpreter/interpreter.h"
#include "modules/others/clicker.h"
#include "modules/others/ibutton.h"
#include "modules/others/mic.h"
#include "modules/others/qrcode_menu.h"
#include "modules/others/tururururu.h"
#include "modules/others/u2f.h"
#if __has_include(<ultra_ui.h>)
#include "modules/others/timer.h"
#endif

void OthersMenu::optionsMenu() {
#if __has_include(<ultra_ui.h>)
    // E3c · «Werkzeuge»: Timer · Wecker · Mikrofon · QR-Codes · Liri · Mehr (Megalodon, USB-HID)
    extern void ultraModuleExtras(const char *, std::vector<Option> &);
    options = {{"Timer", [](){ Timer(); }}};
    {
        std::vector<Option> extra;
        ultraModuleExtras("Others", extra);
        if (!extra.empty()) options.push_back(extra[0]); // Wecker
#if defined(HAS_MICROPHONE)
        options.push_back({"Mikrofon", [this]() { micMenu(); }});
#endif
        options.push_back({"QR-Codes", qrcode_menu});
        { extern void ultraCableMenu(); options.push_back({"Kabel", []() { ultraCableMenu(); }}); }   // S21, ultra_shortcuts.inc
        for (size_t i = 1; i < extra.size(); ++i) options.push_back(extra[i]); // Liri
        options.push_back({"Megalodon", shark_setup});
#if !defined(LITE_VERSION)
        options.push_back({"BadUSB & HID", [this]() { badUsbHidMenu(); }});
#endif
    }
    addOptionToMainMenu();
    loopOptions(options, MENU_TYPE_SUBMENU, "Werkzeuge");
    return;
#endif
    options = {
        {"QRCodes",      qrcode_menu                  },
        {"Megalodon",    shark_setup                  },

#if defined(HAS_MICROPHONE)
        {"Microphone",   [this]() { micMenu(); }      }, //@deveclipse
#endif

// New consolidated BadUSB & HID submenu
#if !defined(LITE_VERSION)
        {"BadUSB & HID", [this]() { badUsbHidMenu(); }},
#endif

#if !defined(LITE_VERSION) && !__has_include(<ultra_ui.h>)
        {"iButton",      setup_ibutton                },
#endif

#if __has_include(<ultra_ui.h>)
        {"Timer", [](){ Timer(); }},
#endif
    };

    addOptionToMainMenu();
    loopOptions(options, MENU_TYPE_SUBMENU, "Others");
}

void OthersMenu::badUsbHidMenu() {
    options = {
#ifndef LITE_VERSION
        {"BadUSB",       [=]() { ducky_setup(hid_usb, false); }   },
        {"USB Keyboard", [=]() { ducky_keyboard(hid_usb, false); }},
#endif

#ifdef USB_as_HID
        {"USB Clicker",  clicker_setup                            },
        {"USB U2F",      u2f_setup                                },
#endif

#if !__has_include(<ultra_ui.h>) // the footer goes back; this row opened the parent a second time
        {"Back",         [this]() { optionsMenu(); }              },
#endif
    };

#if __has_include(<ultra_ui.h>)
    { extern void ultraStayInMenu(const char *); ultraStayInMenu("BadUSB & HID"); }
#else
    loopOptions(options, MENU_TYPE_SUBMENU, "BadUSB & HID");
#endif
}

void OthersMenu::micMenu() {
#if __has_include(<ultra_ui.h>)
    // E3c: Spektrum · Aufnahme · Aufnahmen; stays open after a list/tool (Back = where you came from)
    extern void ultraModuleExtras(const char *, std::vector<Option> &);
    int index = 0;
    while (!(returnToMenu && ultraUnwind())) {
        std::vector<Option> o = {{"Spectrum", mic_test}, {"Record", mic_record_app}};
        ultraModuleExtras("Mic", o);
        index = loopOptions(o, MENU_TYPE_SUBMENU, "Microphone", index);
        if (index < 0) break;
    }
    return;
#endif
    options = {
#if defined(HAS_MICROPHONE)
        {"Spectrum", mic_test                   },
        {"Record",   mic_record_app             },
#endif
        {"Back",     [this]() { optionsMenu(); }},
    };

    loopOptions(options, MENU_TYPE_SUBMENU, "Microphone");
}

void OthersMenu::drawIcon(float scale) {
    clearIconArea();

    // Dynamic radius calculation based on scale for responsive rendering
    int radius = scale * 7;

    // Center circle
    tft.fillCircle(iconCenterX, iconCenterY, radius, bruceConfig.priColor);

    // Concentric arcs - dynamically scaled for different screen sizes
    tft.drawArc(
        iconCenterX, iconCenterY, 2.5 * radius, 2 * radius, 0, 340, bruceConfig.priColor, bruceConfig.bgColor
    );

    tft.drawArc(
        iconCenterX, iconCenterY, 3.5 * radius, 3 * radius, 20, 360, bruceConfig.priColor, bruceConfig.bgColor
    );

    tft.drawArc(
        iconCenterX, iconCenterY, 4.5 * radius, 4 * radius, 0, 200, bruceConfig.priColor, bruceConfig.bgColor
    );

    tft.drawArc(
        iconCenterX,
        iconCenterY,
        4.5 * radius,
        4 * radius,
        240,
        360,
        bruceConfig.priColor,
        bruceConfig.bgColor
    );
}
