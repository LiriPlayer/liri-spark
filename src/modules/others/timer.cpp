/**
 * @file timer.cpp
 * @author Aleksei Gor (https://github.com/AlekseiGor) - Reviewed and optimized by Senape3000
 * @brief Timer - Optimized implementation
 * @version 0.2
 * @date 2026-01-25
 */

#include "timer.h"
#include "core/display.h"
#include "core/utils.h"
#include "modules/others/audio.h"
#if __has_include(<ultra_ui.h>)
#include "core/ultra_menu_state.h"
#include "core/ultra_activity.h"
#include <ultra_ui.h>
extern volatile int ultraFingerX,ultraFingerY;
extern volatile bool ultraFingerDown;
extern void ultraHapticTick();
extern void ultraToolTime(const char *,int,int,bool);
extern void ultraText(const String &,int,int,int,uint16_t,uint16_t);
#define ULTRA_SESSION 1
#endif

// Constants for better maintainability
#define DELAY_VALUE 150
#define INPUT_POLL_DELAY 50          // Delay between input checks to save CPU
#define DISPLAY_UPDATE_INTERVAL 1000 // Update display every second
#define MAX_HOURS 99
#define MAX_MINUTES 59
#define MAX_SECONDS 59

// Enum for better readability
enum SettingMode {
    SETTING_HOURS = 0,
    SETTING_MINUTES = 1,
    SETTING_SECONDS = 2,
    SETTING_SOUND = 3,
    SETTING_COMPLETE = 4
};

Timer::Timer() { setup(); }

Timer::~Timer() {
    tft.fillScreen(bruceConfig.bgColor);
    backToMenu();
}

void Timer::setup() {
    int hours = 0;
    int minutes = 0;
    int seconds = 0;
    playSoundOnFinish = true; // Default: sound enabled
    SettingMode settingMode = SETTING_HOURS;

    char timeString[12];

    tft.fillScreen(bruceConfig.bgColor);
    delay(DELAY_VALUE);

#ifdef ULTRA_SESSION
    int holding=0;
    uint32_t nextRepeat=0;
    ultraStepKeys=true;
#endif
    // Setup loop: configure timer duration and options
    while (true) {
        // Format and display time string
        snprintf(timeString, sizeof(timeString), "%02d:%02d:%02d", hours % 100, minutes % 100, seconds % 100);

        drawMainBorderWithTitle("Timer stellen", false);
#ifdef ULTRA_SESSION
        ultraToolTime(timeString,timerY,settingMode,false);
        drawSoundOption(settingMode==SETTING_SOUND);
#else
        tft.setTextSize(fontSize);
        tft.drawCentreString(timeString, timerX, timerY, 1);

        // Update underline based on current setting mode
        clearUnderline();
        switch (settingMode) {
            case SETTING_HOURS:
                underlineHours();
                drawSoundOption(false); // Show but don't highlight
                break;
            case SETTING_MINUTES:
                underlineMinutes();
                drawSoundOption(false);
                break;
            case SETTING_SECONDS:
                underlineSeconds();
                drawSoundOption(false);
                break;
            case SETTING_SOUND:
                drawSoundOption(true); // Highlight sound option
                break;
            default: break;
        }

#endif
        // Handle ESC/BACK button - exit without starting timer
        if (check(EscPress)) {
#ifdef ULTRA_SESSION
            ultraStepKeys=false;
#endif
            return;
        }

        // Handle increment (NextPress)
        bool more=check(NextPress), less=check(PrevPress);
#ifdef ULTRA_SESSION
        const int side=ultraFingerX<UltraUI::footerEdge(tftWidth,1)?-1:ultraFingerX>=UltraUI::footerEdge(tftWidth,2)?1:0;
        if(!ultraFingerDown || ultraFingerY<tftHeight-40 || settingMode==SETTING_SOUND || isScreenOff || isSleeping)holding=0;
        else if(more || less){holding=more?1:-1;nextRepeat=millis()+420;}
        else if(side!=holding)holding=0;
        else if(holding && int32_t(millis()-nextRepeat)>=0){
            more=holding>0;less=holding<0;nextRepeat=millis()+95;
        }
#endif
        if (more) {
            switch (settingMode) {
                case SETTING_HOURS: hours = (hours >= MAX_HOURS) ? 0 : hours + 1; break;
                case SETTING_MINUTES: minutes = (minutes >= MAX_MINUTES) ? 0 : minutes + 1; break;
                case SETTING_SECONDS: seconds = (seconds >= MAX_SECONDS) ? 0 : seconds + 1; break;
                case SETTING_SOUND:
                    playSoundOnFinish = !playSoundOnFinish; // Toggle
                    break;
                default: break;
            }
        }

        // Handle decrement (PrevPress)
        if (less) {
            switch (settingMode) {
                case SETTING_HOURS: hours = (hours <= 0) ? MAX_HOURS : hours - 1; break;
                case SETTING_MINUTES: minutes = (minutes <= 0) ? MAX_MINUTES : minutes - 1; break;
                case SETTING_SECONDS: seconds = (seconds <= 0) ? MAX_SECONDS : seconds - 1; break;
                case SETTING_SOUND:
                    playSoundOnFinish = !playSoundOnFinish; // Toggle
                    break;
                default: break;
            }
        }

        // Handle selection (SelPress) - move to next field or start timer
        if (check(SelPress)) {
            settingMode = static_cast<SettingMode>(settingMode + 1);

            // If completed all fields and timer is valid, start countdown
            if (settingMode >= SETTING_COMPLETE) {
                if (hours > 0 || minutes > 0 || seconds > 0) {
                    duration = (hours * 3600 + minutes * 60 + seconds) * 1000;
                    break; // Exit setup, proceed to loop()
                }
                // If timer is 0:0:0, reset to first field
                settingMode = SETTING_HOURS;
            }
        }

        delay(INPUT_POLL_DELAY); // CPU saving delay
    }

#ifdef ULTRA_SESSION
    ultraStepKeys=false;
#endif
    // Start the countdown
    loop();
}

bool Timer::responsiveDelay(unsigned long ms) {
    unsigned long start = millis();
    while (millis() - start < ms) {
        if (check(SelPress) || check(EscPress)) {
            return true; // Button Pressed
        }
        delay(10); // Check every 10ms
    }
    return false; // Timeout
}

void Timer::loop() {
#ifdef ULTRA_SESSION
    RunningActivity live(Activity::Timer,duration);
    bool paused=false,wasPaused=false;
#else
    unsigned long startMillis = millis();
#endif
    unsigned long lastUpdateMillis = 0;

    int lastSeconds = -1; // Track last displayed value to avoid unnecessary redraws
    char timeString[12];

    tft.fillScreen(bruceConfig.bgColor);

    // Countdown loop
    while (true) {
        unsigned long currentMillis = millis();

        // Calculate elapsed time (handles millis() overflow correctly)
#ifdef ULTRA_SESSION
        const unsigned long remaining=ultraCountdown(paused);
        const unsigned long elapsedMillis=remaining?0:duration;
#else
        unsigned long elapsedMillis = currentMillis - startMillis;
#endif

#if __has_include(<ultra_ui.h>)
        while (ultraHangTest) vTaskDelay(pdMS_TO_TICKS(50)); // test only: simulated hang
#endif
        // Check for ESC/BACK button - exit timer
        if (check(EscPress)) { break; }

        // Check if timer has completed
        if (elapsedMillis >= duration) {
            // Play alarm pattern only if enabled
            if (playSoundOnFinish) { playAlarmPattern(); }
            break;
        }

        // Update display only once per second to reduce flicker and CPU usage
#ifdef ULTRA_SESSION
        if(currentMillis-lastUpdateMillis>=100 || lastSeconds<0){
            const unsigned long remainingMillis=((remaining+999UL)/1000UL)*1000UL;
#else
        if (currentMillis - lastUpdateMillis >= DISPLAY_UPDATE_INTERVAL) {
            unsigned long remainingMillis = duration - elapsedMillis;
#endif

            int seconds = (remainingMillis / 1000) % 60;
            int minutes = (remainingMillis / 60000) % 60;
            int hours = (remainingMillis / 3600000) % 100;

            // Only redraw if the seconds value changed
            const int total=remainingMillis/1000;
#ifdef ULTRA_SESSION
            if(paused!=wasPaused){wasPaused=paused;lastSeconds=-1;}
#endif
            if (total != lastSeconds) {
                snprintf(timeString, sizeof(timeString), "%02d:%02d:%02d", hours, minutes, seconds);
#ifdef ULTRA_SESSION
                char line[24];
                snprintf(line,sizeof(line),"%s%s",paused?"II ":"",timeString);
                ultraToolStatus(line);
#endif

#ifdef ULTRA_SESSION
                drawMainBorder(false);
                ultraToolTime(timeString,timerY,-1,false);
                tft.fillRect(40,timerY+42,tftWidth-80,32,bruceConfig.bgColor);
                if(paused)ultraText("Pause",timerX,timerY+58,tftWidth-80,bruceConfig.priColor,bruceConfig.bgColor);
#else
                // Calculate optimal font size based on display width
                uint8_t f_size = 4;
                for (uint8_t i = 4; i > 0; i--) {
                    if (i * LW * 8 < (tftWidth - BORDER_PAD_X * 2)) {
                        f_size = i;
                        break;
                    }
                }

                drawMainBorder(false);
                tft.setTextSize(f_size);
                tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
                tft.drawCentreString(timeString, timerX, timerY, 1);

#endif
                lastSeconds = total;
            }

            lastUpdateMillis = currentMillis;
        }

        delay(INPUT_POLL_DELAY); // CPU saving delay
    }
}

void Timer::playAlarmPattern() {
#ifdef ULTRA_SESSION
    ultraToolAttention(); // bring the finished timer to the front, exactly once
    ultraToolStatus("abgelaufen");
#endif
    // Display "TIME'S UP!" message
    tft.fillScreen(bruceConfig.bgColor);
    drawMainBorderWithTitle("Timer abgelaufen", false);

    tft.setTextSize(FM);
    tft.setTextColor(TFT_RED, bruceConfig.bgColor);
    tft.drawCentreString("ZEIT IST UM", timerX, timerY - LH, 1);

    tft.setTextSize(FP);
    tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
    tft.drawCentreString("Tippen = Stopp", timerX, timerY + (2 * LH), 1);

    // Alarm pattern loop - continues until user stops it
    while (true) {
        // Check if user wants to stop the alarm
        if (check(SelPress) || check(EscPress)) { break; }

        // Pattern:
#ifdef ULTRA_SESSION
        ultraHapticTick(); // no buzzer on the Ultra: vibrate
#endif
        _tone(2000, 1000);

        if (check(SelPress) || check(EscPress)) { break; }
        if (responsiveDelay(100)) { break; }

        _tone(6000, 1000);

        if (check(SelPress) || check(EscPress)) { break; }
        if (responsiveDelay(50)) { break; }

        _tone(6000, 1000);
        if (check(SelPress) || check(EscPress)) { break; }
        if (responsiveDelay(800)) { break; }
    }
}

void Timer::clearUnderline() {
    tft.drawLine(BORDER_PAD_X, underlineY, tftWidth - BORDER_PAD_X, underlineY, bruceConfig.bgColor);
}

void Timer::underlineHours() {
    tft.drawLine(
        timerX - (4 * LW * fontSize),
        underlineY,
        timerX - (2 * LW * fontSize),
        underlineY,
        bruceConfig.priColor
    );
}

void Timer::underlineMinutes() {
    tft.drawLine(
        timerX - (LW * fontSize), underlineY, timerX + (LW * fontSize), underlineY, bruceConfig.priColor
    );
}

void Timer::underlineSeconds() {
    tft.drawLine(
        timerX + (2 * LW * fontSize),
        underlineY,
        timerX + (4 * LW * fontSize),
        underlineY,
        bruceConfig.priColor
    );
}

void Timer::drawSoundOption(bool highlight) {
    int optionY = underlineY + (2 * LH); // Position below timer

    tft.setTextSize(FP);

    // Choose colors based on highlight state
    uint16_t textColor = highlight ? bruceConfig.priColor : TFT_DARKGREY;
    uint16_t statusColor = playSoundOnFinish ? TFT_GREEN : TFT_RED;

    // Clear the line first
    tft.fillRect(BORDER_PAD_X, optionY, tftWidth - BORDER_PAD_X * 2, LH + 2, bruceConfig.bgColor);

#ifdef ULTRA_SESSION
    extern void ultraText(const String &, int, int, int, uint16_t, uint16_t);
    tft.fillRect(BORDER_PAD_X, optionY, tftWidth - BORDER_PAD_X * 2, 32, bruceConfig.bgColor);
    ultraText(playSoundOnFinish ? "Ton: Ein" : "Ton: Aus", timerX, optionY + 12, tftWidth - 80, highlight ? bruceConfig.priColor : 0xb5b6, bruceConfig.bgColor);
    if (highlight) tft.drawFastHLine(timerX - 40, optionY + 28, 80, bruceConfig.priColor);
    return;
#endif
    // Build the option text
    char optionText[32];
    snprintf(optionText, sizeof(optionText), "Play sound: %s", playSoundOnFinish ? "ON" : "OFF");

    tft.setTextColor(textColor, bruceConfig.bgColor);
    tft.drawCentreString(optionText, timerX, optionY, 1);

    // Optional: Draw a small indicator if highlighted
    if (highlight) {
        int indicatorY = optionY + LH + 2;
        int textWidth = strlen(optionText) * LW;
        int startX = timerX - (textWidth / 2);
        int endX = timerX + (textWidth / 2);

        tft.drawLine(startX, indicatorY, endX, indicatorY, bruceConfig.priColor);
    }
}
