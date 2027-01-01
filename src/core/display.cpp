#include "display.h"
#if __has_include(<ultra_ui.h>)
#include <ultra_ui.h>
#include "ultra_menu_state.h"
#include "ultra_activity.h"
#include "ultra_time.h"
#include "ultra_theme.h"
#include "ultra_groups.h"   // E3: menu groups (pure)
#include "ultra_german.h"   // N6: German text at drawing time
#include "ultra_menu_ui.h"  // E5: Inter-Texte, Symbole, Kopf/Fuss nach Schriftprobe
#define ULTRA_ROUNDED_UI 1
#endif
#include "epaper.h"
#include "core/wifi/webInterface.h" // for server
#include "core/wifi/wg.h"           //for isConnectedWireguard to print wireguard lock
#include "hal/power/gauge.h"
#include "mykeyboard.h"
#include "settings.h" //for timeStr
#include "utils.h"
#include <JPEGDecoder.h>
#include <interface.h> //for charging ischarging to print charging indicator
#include <memory>

#define MAX_MENU_SIZE (int)(tftHeight / 25)

uint8_t mainMenuGridColumns = 0;
bool (*gridPageTapHandler)(int x, int y, int currentIndex, int &newIndex) = nullptr;

#if defined(HAS_TOUCH)
static bool s_pageUpVisible = false, s_pageDownVisible = false;
static int s_pageUpX = 0, s_pageUpY = 0, s_pageUpW = 0, s_pageUpH = 0;
static int s_pageDownX = 0, s_pageDownY = 0, s_pageDownW = 0, s_pageDownH = 0;
static int s_pageUpTargetIndex = 0, s_pageDownTargetIndex = 0;
#endif

// Send the ST7789 into or out of sleep mode
void panelSleep(bool on) {
#if defined(ST7789_2_DRIVER) || defined(ST7789_DRIVER)
    if (on) {
        tft.writecommand(0x10); // SLPIN: panel off
        delay(5);
    } else {
        tft.writecommand(0x11); // SLPOUT: panel on
        delay(120);
    }
#endif
    // Disables tft writings on the display
    tft.setSleepMode(on);
}

// Boards without their own isCharging() fall back to the HAL (gauge IC or analog divider heuristic)
bool __attribute__((weak)) isCharging() { return hal_gauge_is_charging(); }
/***************************************************************************************
** Function name: displayScrollingText
** Description:   Scroll large texts into screen
***************************************************************************************/
// E-paper can't animate: every step costs a panel refresh, so scroll less often and
// further per step.
#if defined(E_PAPER_DISPLAY)
#define SCROLL_TEXT_INTERVAL_MS 2000
#define SCROLL_TEXT_STEP 5
#else
#define SCROLL_TEXT_INTERVAL_MS 200
#define SCROLL_TEXT_STEP 1
#endif

void displayScrollingText(const String &text, Opt_Coord &coord, bool highlight) {
    int len = text.length();
    String displayText = text + "        "; // Add spaces for smooth looping
    int scrollLen = len + 8;                // Full text plus space buffer
    static int i = 0;
    static long _lastmillis = 0;
    uint16_t fg = highlight ? coord.bgcolor : coord.fgcolor;
    uint16_t bg = highlight ? coord.fgcolor : coord.bgcolor;
    tft.setTextColor(fg, bg);
    if (len < coord.size) {
        // Text fits within limit, no scrolling needed
        return;
    } else if (millis() > _lastmillis + SCROLL_TEXT_INTERVAL_MS) {
        String scrollingPart =
            displayText.substring(i, i + (coord.size - 1)); // Display charLimit characters at a time
        // Clear the previous text before printing the new one, on the same background the
        // text is printed on.
        tft.fillRect(coord.x, coord.y, (coord.size - 1) * LW * tft.getTextSize(), LH * tft.getTextSize(), bg);
        tft.setCursor(coord.x, coord.y);
        tft.print(scrollingPart);
        _lastmillis = millis();
        if (i == 0) _lastmillis += 1000;        // linger on the start of the text
        if (i >= scrollLen - coord.size) i = 0; // Loop back
        else {
            i += SCROLL_TEXT_STEP;
            if (i > scrollLen - coord.size) i = scrollLen - coord.size; // last step lands on the end
        }
    }
}

/***************************************************************************************
** Function name: drawGradientButton
** Description:   Rounded button with a vertical gradient fill and a 1px border: the submenu items and the
**                touch footer buttons. The fill is built from the same rounded rectangle as the border (two
**                rounded caps plus plain bands between them), so no gradient is ever painted outside the
* corners.
***************************************************************************************/
static void drawGradientButton(
    int x, int y, int w, int h, uint16_t topColor, uint16_t bottomColor, uint16_t borderColor, int maxRadius
) {
    const int r = min(maxRadius, h / 2);
#if defined(E_PAPER_DISPLAY)
    // E-paper is 1-bit: blended colours get thresholded into specks, so plain background instead.
    tft.fillRoundRect(x, y, w, h, r, bruceConfig.bgColor);
#else
    const int midTop = y + r;
    const int midH = h - 2 * r;
    if (midH < r || midH < 2) {
        // too short for a banded gradient: single rounded fill in the mid colour
        tft.fillRoundRect(x, y, w, h, r, blendColors(topColor, bottomColor, 128));
    } else {
        tft.fillRoundRect(x, y, w, 2 * r, r, blendColors(topColor, bottomColor, 0));
        tft.fillRoundRect(x, y + h - 2 * r, w, 2 * r, r, blendColors(topColor, bottomColor, 255));
        const int bands = min(6, midH);
        for (int band = 0; band < bands; band++) {
            const uint8_t amount = static_cast<uint8_t>((band * 255) / max(1, bands - 1));
            const int y0 = midTop + (midH * band) / bands;
            const int y1 = midTop + (midH * (band + 1)) / bands;
            tft.fillRect(x, y0, w, y1 - y0, blendColors(topColor, bottomColor, amount));
        }
    }
#endif
    tft.drawRoundRect(x, y, w, h, r, borderColor);
}

/***************************************************************************************
** Function name: TouchFooter
** Description:   Draw touch screen footer
***************************************************************************************/
#ifdef ULTRA_ROUNDED_UI
namespace MenuType {
#include "ultra_menu_font.inc"
// Decode one character without cutting through a UTF-8 sequence.
static const Letter &next(const String &s,int &i) {
    const uint8_t c=s[i++];
    if(c>=32 && c<=126) return letters[c-32];
    if(c<32) return letters[0];
    if(c==195 && i<int(s.length())) {
        const uint8_t extra[]={164,182,188,132,150,156,159,169,168,160};
        for(int j=0;j<10;j++) if(uint8_t(s[i])==extra[j]) {++i;return letters[95+j];}
    }
    while(i<int(s.length()) && (s[i]&192)==128) ++i;
    return letters['?'-32];
}
// E5: Masse mit Inter (Kachelschrift der Ausrichtung), gleiche Schnittstelle wie bisher.
static const UltraFaceTypes::Font &tileFont() {
    return UltraType::font(tftWidth>tftHeight?UltraFaceData::MF_TILE_Q:UltraFaceData::MF_TILE_H);
}
static int tileTrack() { return tftWidth>tftHeight?0:-2; }
static int fit(const String &s,int from,int room,bool words) {
    const char *b=s.c_str()+from;
    const uint8_t *p=(const uint8_t *)b;
    int end=from,word=from;
    while(*p) {
        const uint8_t *q=p; UltraMenu::nextCp(q);
        if(UltraMenu::width4(tileFont(),b,tileTrack(),int(q-(const uint8_t*)b))/4>room) return words && word>from ? word : end;
        if(*p==' ' || *p=='-') word=from+int(q-(const uint8_t*)b);   // N6: "Liri-/Fernbedienung"
        p=q; end=from+int(p-(const uint8_t*)b);
    }
    return end;
}
}
static void ultraPlotPx(int x,int y,uint16_t c) { auto *cv=tft.native(); if(cv) cv->drawPixel(x,y,c); }
int ultraTextWidth(const String &s) {
    return UltraMenu::width(MenuType::tileFont(),s.c_str(),MenuType::tileTrack());
}
void ultraText(const String &s,int cx,int cy,int room,uint16_t ink,uint16_t bg) {
    if(tft.getLogging()) {
        tft.setTextColor(ink,bg);
        tft.setTextSize(FP);
        tft.log_drawString(s,DRAWCENTRESTRING,cx,cy-8);
        tft.drawString("",0,0); // end the logger's draw scope without painting bitmap text
    }
    if(!tft.native() || room<16) return;
    UltraMenu::plot()=ultraPlotPx;
    const auto &f=MenuType::tileFont();
    UltraMenu::textCentre(f,s.c_str(),cx,UltraMenu::baseFor(f,cy),MenuType::tileTrack(),ink,bg,room);
}
#include "ultra_time_digits.inc"
// Fixed cells keep the marker still even on transitions such as 09 -> 10.
void ultraToolTime(const char *time,int cy,int field,bool recording){
    const int n=strlen(time);
    const bool small=n>8;
    const int w=small?25:42,h=small?36:56;
    const int left=(tftWidth-w*n)/2, top=cy-h/2;
    const auto &p=SparkUI::menu();
    const uint16_t bg=bruceConfig.bgColor;
    GuitionCanvasGuard frame;
    tft.fillRect(24,cy-33,tftWidth-48,72,bg);
    if(left<24 || !tft.native()){ultraText(time,tftWidth/2,cy,tftWidth-64,p.text,bg);return;}
    for(int j=0;j<n;++j){
        const char ch=time[j];
        const int id=ch>='0' && ch<='9'?ch-'0':ch==':'?10:ch=='/'?11:12;
        const auto *pix=(small?ToolTime::digits38:ToolTime::digits62)+id*w*h/2;
        const uint16_t ink=recording?0xfaaa:field==j/3 && id<10?p.accent:id==10?p.secondary:p.text;
        uint16_t shade[16];for(int k=0;k<16;++k)shade[k]=UltraMenu::over(ink,bg,k*17);
        for(int k=0;k<w*h;++k){
            const int a=(pix[k/2]>>(k%2?0:4))&15;
            if(a)ultraPlotPx(left+j*w+k%w,top+k/w,shade[a]);
        }
    }
    if(field>=0 && field<3)tft.fillRoundRect(left+field*3*w+4,cy+32,2*w-8,4,2,p.accent);
}
UltraMenu::Theme ultraMenuTheme() {
    const auto &p=SparkUI::menu();
    return {p.accent,p.secondary,p.surface,p.active};
}
// E5: Kopf nach Vorlage (hoch zweizeilig mit Elternname, quer Titel links/Eltern rechts).
const char *ultraHeaderStatus=nullptr; // E5: Schnellzugriff zeigt den Akku statt der Uhrzeit
void ultraMenuHeader(const char *title,const char *parent,int pages,int page) {
    UltraMenu::plot()=ultraPlotPx;
    char clock[8]="";
    if(clock_set) { const tm t=ultraLocal(_rtc.getTimeStruct()); snprintf(clock,sizeof clock,"%02d:%02d",t.tm_hour,t.tm_min); }
    const bool q=tftWidth>tftHeight;
    if(ultraHeaderStatus && !strcmp(title,"Schnellzugriff")){
        const auto &p=SparkUI::menu();
        const int x=tftWidth-152, cy=q?42:44;
        const auto &f=UltraType::font(q?UltraFaceData::MF_TITLE_Q:UltraFaceData::MF_TITLE_H);
        UltraMenu::text(f,title,56,UltraMenu::baseFor(f,cy),-4,p.text,0,x-62);
        UltraMenu::rr(x,cy-21,100,42,21,p.active,0);
        const auto &small=UltraType::font(UltraFaceData::MF_STAT);
        UltraMenu::textCentre(small,ultraHeaderStatus,x+41,UltraMenu::baseFor(small,cy),-2,p.text,p.active,64);
        UltraMenu::icon("next",21,x+72,cy-10,p.accent,p.active);
        return;
    }
    UltraMenu::header(q,title,parent,pages,page,clock_set?clock:nullptr,ultraMenuTheme(),tftWidth);
}

#endif
void TouchFooter(uint16_t color) {
#if defined(HAS_TOUCH)
#ifdef ULTRA_ROUNDED_UI
    const int top = tftHeight-(ultraStepKeys?40:0);
    tft.setTextColor(color);
    tft.setTextSize(FP);
    for (int i = 0; i < 3; i++) {
        const int left = UltraUI::footerEdge(tftWidth, i) + 2;
        const int right = UltraUI::footerEdge(tftWidth, i + 1) - 2;
        const uint16_t bg=i==1?SparkUI::menu().focus:SparkUI::menu().active;
        tft.fillRoundRect(left,top,right-left,ultraStepKeys?48:UltraUI::footerHeight,11,bg);
        ultraText(i==0?(ultraStepKeys?"-":"<"):i==1?"OK":(ultraStepKeys?"+":">"),(left+right)/2,top+(ultraStepKeys?24:11),right-left-10,i==1?0:0xffff,bg);
    }
    tft.setTextSize(FM);
#else
    const int third = tftWidth / 3;
    const int gap = 2;
    // Fixed size, ending 1 px above the bottom of the screen; the main border stays clear of them
    // (BORDER_OFFSET_BOTTOM).
    const int top = tftHeight - 1;
    const int height = TOUCH_FOOTER_HEIGHT;
    tft.setTextColor(color);
    tft.setTextSize(FM);
    for (int i = 0; i < 3; i++) {
        const int left = i == 0 ? BORDER_OFFSET_FROM_SCREEN_EDGE : i * third + gap;
        const int right = i == 2 ? tftWidth - BORDER_OFFSET_FROM_SCREEN_EDGE : (i + 1) * third - gap;
        String label = i == 0 ? "PREV" : (i == 1 ? "SEL" : "NEXT");
        drawGradientButton(
            left,
            top,
            right - left,
            height,
            blendColors(bruceConfig.bgColor, color, 15),
            blendColors(bruceConfig.bgColor, color, 60),
            color,
            FP + 4
        );
        tft.drawCentreString(label, (left + right) / 2, top + (height - (LH - 1) * FM) / 2, 1);
    }
#endif
#endif
}

#if defined(HAS_TOUCH)
static inline bool inRect(int px, int py, int x, int y, int w, int h) {
    return px >= x && px < x + w && py >= y && py < y + h;
}

// Close button rectangle
#ifdef ULTRA_ROUNDED_UI
#define CLOSE_BTN_W UltraUI::closeWidth
#define CLOSE_BTN_H 26
#define CLOSE_BTN_X (tftWidth - UltraUI::statusInset - CLOSE_BTN_W)
#define CLOSE_BTN_Y 9
#else
#define CLOSE_BTN_W (5 * LW * FM + 4)
#define CLOSE_BTN_H (LH * FM + 4)
#define CLOSE_BTN_X (tftWidth - BORDER_OFFSET_FROM_SCREEN_EDGE - CLOSE_BTN_W)
#define CLOSE_BTN_Y BORDER_OFFSET_FROM_SCREEN_EDGE

#endif
/***************************************************************************************
** Function name: drawCloseButton
** Description:   Close button in the top-right corner (a drawn X, not text). It fills the same rectangle
**                that loopOptions() hit-tests as the close tap zone (CLOSE_BTN_* macros).
***************************************************************************************/
static void drawCloseButton() {
    const int w = CLOSE_BTN_W;
    const int h = CLOSE_BTN_H;
    // Flush with the main border
    const int x = CLOSE_BTN_X;
    const int y = CLOSE_BTN_Y;

    tft.fillRoundRect(x, y, w, h, 5, bruceConfig.bgColor);
    tft.drawRoundRect(x, y, w, h, 5, bruceConfig.priColor);

    // X centred in the button
    const int cx = x + w / 2;
    const int cy = y + h / 2;
    const int r = max(3, h / 4);
    for (int o = 0; o < 2; o++) {
        tft.drawLine(cx - r, cy - r + o, cx + r, cy + r + o, bruceConfig.priColor);
        tft.drawLine(cx - r, cy + r + o, cx + r, cy - r + o, bruceConfig.priColor);
    }
}

// Page up/down buttons gradient fill like the sub menu items with a triangle and drawn faded when not usable.
[[maybe_unused]] static void drawPageButton(int x, int y, int w, int h, bool up, bool enabled) {
    const uint16_t pri = bruceConfig.priColor;
    const uint16_t bg = bruceConfig.bgColor;
#if defined(E_PAPER_DISPLAY)
    const uint16_t color = pri;
#else
    const uint16_t color = enabled ? pri : blendColors(bg, pri, 60);
#endif
    // The up button gradient is reversed
    const uint16_t dark = blendColors(bg, pri, enabled ? 15 : 5);
    const uint16_t light = blendColors(bg, pri, enabled ? 60 : 20);
    drawGradientButton(x, y, w, h, up ? light : dark, up ? dark : light, color, 5);
    const int cx = x + w / 2;
    const int cy = y + h / 2;
    const int tri = 7;
#if defined(E_PAPER_DISPLAY)
    // A faded colour does not survive 1-bit: a button that cannot be used gets an outlined arrow instead
    if (!enabled) {
        if (up) tft.drawTriangle(cx, cy - tri, cx - tri, cy + tri - 2, cx + tri, cy + tri - 2, pri);
        else tft.drawTriangle(cx, cy + tri, cx - tri, cy - tri + 2, cx + tri, cy - tri + 2, pri);
        return;
    }
#endif
    if (up) tft.fillTriangle(cx, cy - tri, cx - tri, cy + tri - 2, cx + tri, cy + tri - 2, color);
    else tft.fillTriangle(cx, cy + tri, cx - tri, cy - tri + 2, cx + tri, cy - tri + 2, color);
}
#endif
/***************************************************************************************
** Function name: TouchFooter
** Description:   Draw touch screen footer
***************************************************************************************/
void MegaFooter(uint16_t color) {
    tft.drawRoundRect(
        BORDER_OFFSET_FROM_SCREEN_EDGE,
        tftHeight + BORDER_OFFSET_FROM_SCREEN_EDGE - 3,
        tftWidth - 2 * BORDER_OFFSET_FROM_SCREEN_EDGE,
        TOUCH_FOOTER_HEIGHT - BORDER_OFFSET_FROM_SCREEN_EDGE + 3,
        FP + 4,
        color
    );
    tft.setTextColor(color);
    tft.setTextSize(FM);
    tft.drawCentreString("Exit", tftWidth / 6, tftHeight + BORDER_OFFSET_FROM_SCREEN_EDGE - 1, 1);
    tft.drawCentreString("UP", tftWidth / 2, tftHeight + BORDER_OFFSET_FROM_SCREEN_EDGE - 1, 1);
    tft.drawCentreString("DOWN", 5 * tftWidth / 6, tftHeight + BORDER_OFFSET_FROM_SCREEN_EDGE - 1, 1);
}

/***************************************************************************************
** Function name: resetTftDisplay
** Description:   set cursor to 0,0, screen and text to default color
***************************************************************************************/
void resetTftDisplay(int x, int y, uint16_t fc, int size, uint16_t bg, uint16_t screen) {
    tft.setCursor(x, y);
    tft.fillScreen(screen);
    tft.setTextSize(size);
    tft.setTextColor(fc, bg);
    tft.setTextDatum(0);
}

/***************************************************************************************
** Function name: setTftDisplay
** Description:   set cursor, font color, size and bg font color
***************************************************************************************/
void setTftDisplay(int x, int y, uint16_t fc, int size, uint16_t bg) {
    if (x >= 0 && y < 0) tft.setCursor(x, tft.getCursorY());      // if -1 on x, sets only y
    else if (x < 0 && y >= 0) tft.setCursor(tft.getCursorX(), y); // if -1 on y, sets only x
    else if (x >= 0 && y >= 0) tft.setCursor(x, y);               // if x and y > 0, sets both
    tft.setTextSize(size);
    tft.setTextColor(fc, bg);
}

void turnOffDisplay() { setBrightness(0, false); }

bool wakeUpScreen() {
    previousMillis = millis();
    if (isScreenOff) {
        isScreenOff = false;
        dimmer = false;
        getBrightness();
        vTaskDelay(pdMS_TO_TICKS(200));
        return true;
    } else if (dimmer) {
        dimmer = false;
        getBrightness();
        vTaskDelay(pdMS_TO_TICKS(200));
        return true;
    }
    return false;
}

/***************************************************************************************
** Function name: wrapText
** Description:   Wrap text to fit within a maximum width, returning vector of lines
***************************************************************************************/
std::vector<String> wrapText(const String &text, int maxCharsPerLine) {
    std::vector<String> lines;
    if (maxCharsPerLine <= 0) return lines;

    String remaining = text;
    while (remaining.length() > 0) {
        if (remaining.length() <= maxCharsPerLine) {
            lines.push_back(remaining);
            break;
        }
        // Find last space within maxCharsPerLine
        int splitPos = -1;
        for (int i = maxCharsPerLine - 1; i >= 0; i--) {
            if (remaining[i] == ' ' || remaining[i] == '-' || remaining[i] == '_') {
                splitPos = i;
                break;
            }
        }
        if (splitPos <= 0) {
            // No word boundary found, force split at max
            splitPos = maxCharsPerLine;
        }
        lines.push_back(remaining.substring(0, splitPos));
        remaining = remaining.substring(splitPos + (remaining[splitPos]==' ' ? 1 : 0));
    }
    return lines;
}

/***************************************************************************************
** Function name: displayRedStripe
** Description:   Display Red Stripe with information (supports multi-line text wrapping)
***************************************************************************************/
#ifdef ULTRA_ROUNDED_UI
// NL3: everything behind a message at 3/8 brightness, so it stands out and the buttons look inactive.
// Two RGB565 pixels per step, rotation does not matter. Call with the display lock held.
static void ultraDimScreen() {
    auto *canvas = static_cast<Arduino_Canvas *>(tft.native());
    uint32_t *px = canvas ? reinterpret_cast<uint32_t *>(canvas->getFramebuffer()) : nullptr;
    if (!px) return;
    for (size_t n = size_t(tft.width()) * tft.height() / 2; n; --n, ++px) {
        const uint32_t c = *px;
        if (c) *px = ((c >> 2) & 0x39E739E7u) + ((c >> 3) & 0x18E318E3u);
    }
}
#endif
void displayRedStripe(const String &text, uint16_t fgcolor, uint16_t bgcolor) {
    // detect if not running in interactive mode -> show nothing onscreen and return immediately
    // if (server || isSleeping || isScreenOff) return; // webui is running

#ifdef ULTRA_ROUNDED_UI
    GuitionCanvasGuard frame;
    const int w=tftWidth-80;
    const String german(UltraGerman::say(text.c_str()));
    const int rows=(tftHeight-104)/27;
    int cuts[20]={},used=0;
    while(used<min(rows,19) && cuts[used]<int(german.length())) {
        const int end=MenuType::fit(german,cuts[used],w-36,true);
        cuts[++used]=end;
    }
    const int height=used*27+34,top=(tftHeight-height)/2;
    const uint16_t edge=bgcolor==TFT_BLUE?SparkUI::menu().accent:bgcolor;
    if(bgcolor==TFT_BLUE)tft.fillScreen(TFT_BLACK);
    else if(bgcolor==TFT_RED || bgcolor==TFT_YELLOW || bgcolor==TFT_DARKGREEN)ultraDimScreen();
    tft.fillRoundRect(37,top-3,w+6,height+6,23,edge);
    tft.fillRoundRect(40,top,w,height,20,SparkUI::menu().surface);
    tft.fillRoundRect(tftWidth/2-24,top+6,48,5,2,edge);
    for(int j=0;j<used;j++) {
        String line=german.substring(cuts[j],cuts[j+1]);
        line.trim();
        if(j==used-1 && cuts[used]<int(german.length())) line+="..";
        ultraText(line,tftWidth/2,top+30+j*27,w-36,TFT_WHITE,SparkUI::menu().surface);
    }
    return;
#endif
    int size;
    if (fgcolor == bgcolor && fgcolor == TFT_WHITE) fgcolor = TFT_BLACK;

    // Calculate max chars per line based on font size
    int maxCharsFM = (tftWidth - 2 * BORDER_PAD_X) / (LW * FM);
    int maxCharsFP = (tftWidth - 2 * BORDER_PAD_X) / (LW * FP);

    // Determine if we need to wrap the text
    std::vector<String> wrappedLines;

    if (text.length() * LW * FM < (tftWidth - 2 * FM * LW)) {
        // Text fits with FM font
        size = FM;
        wrappedLines = wrapText(text, maxCharsFM);
    } else {
        // Text needs FP font or larger
        size = FP;
        wrappedLines = wrapText(text, maxCharsFP);
    }

    // Line pitch must fit the actual glyph height at this size, or wrapped lines overlap.
    int lineHeight = LH * size + 2;
    int boxHeight = wrappedLines.size() * lineHeight + 8;

    tft.drawPixel(0, 0, 0);
    tft.fillRoundRect(
        BORDER_PAD_X, tftHeight / 2 - boxHeight / 2, tftWidth - 2 * BORDER_PAD_X, boxHeight, 7, bgcolor
    );
    tft.setTextColor(fgcolor, bgcolor);
    tft.setTextSize(size);

    // Draw each line centered
    int startY = tftHeight / 2 - (wrappedLines.size() * lineHeight) / 2;
    for (size_t i = 0; i < wrappedLines.size(); i++) {
        tft.drawCentreString(wrappedLines[i], tftWidth / 2, startY + i * lineHeight);
    }
}

void drawButton(
    int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color, const char *text, bool inverted = false
) {
    if (inverted) {
        tft.fillRoundRect(x, y, w, h, 5, color);
    } else {
        tft.fillRoundRect(x, y, w, h, 5, TFT_BLACK);
        tft.drawRoundRect(x, y, w, h, 5, color);
    }
    tft.setTextColor(inverted ? TFT_BLACK : color);
    tft.drawString(text, x + w / 2, y + h);
}

int8_t displayMessage(
    const char *message, const char *leftButton, const char *centerButton, const char *rightButton,
    uint16_t color
) {

    uint8_t oldTextDatum = tft.getTextDatum();

    tft.setTextColor(color);
    tft.setTextSize(FM);
    tft.setTextDatum(TC_DATUM);

    // Handle newline characters in message
    String msg = String(message);
    int y = tftHeight / 2 - 20;
    int start = 0;
    int end = msg.indexOf('\n');

    while (end != -1) {
        tft.drawString(msg.substring(start, end), tftWidth / 2, y);
        y += FM * LH;
        start = end + 1;
        end = msg.indexOf('\n', start);
    }
    tft.drawString(msg.substring(start), tftWidth / 2, y);

    tft.setTextDatum(BC_DATUM);
    int16_t buttonHeight = LH * FM + 4;
    int16_t buttonY = tftHeight - buttonHeight - BORDER_OFFSET_BOTTOM;
    int16_t buttonWidth = tftWidth / 3 - BORDER_PAD_X;

    int8_t totalButtons = (leftButton ? 1 : 0) + (centerButton ? 1 : 0) + (rightButton ? 1 : 0);
    int8_t selected = 0; // Start at first available button
    bool redraw = true;

    while (true) {
        if (check(PrevPress) || check(EscPress)) {
            selected = (selected - 1 + totalButtons) % totalButtons; // Cycle backward
            redraw = true;
        }
        if (check(NextPress)) {
            selected = (selected + 1) % totalButtons; // Cycle forward
            redraw = true;
        }
        if (check(SelPress)) { break; }

        // Draw buttons with selection highlighting
        int8_t index = 0;

        if (redraw) {
            if (leftButton) {
                drawButton(
                    BORDER_OFFSET_FROM_SCREEN_EDGE,
                    buttonY,
                    buttonWidth,
                    buttonHeight,
                    color,
                    leftButton,
                    selected == index
                );
                index++;
            }

            if (centerButton) {
                drawButton(
                    tftWidth / 3 + BORDER_OFFSET_FROM_SCREEN_EDGE,
                    buttonY,
                    buttonWidth,
                    buttonHeight,
                    color,
                    centerButton,
                    selected == index
                );
                index++;
            }

            if (rightButton) {
                drawButton(
                    tftWidth * 2 / 3 + BORDER_OFFSET_FROM_SCREEN_EDGE,
                    buttonY,
                    buttonWidth,
                    buttonHeight,
                    color,
                    rightButton,
                    selected == index
                );
            }
            redraw = false;
        }

        delay(10);
    }

    tft.setTextDatum(oldTextDatum);

    return selected;
}

void displayError(const String &txt, bool waitKeyPress) {
    displayRedStripe(txt);
    Serial.println("ERR: " + txt);
#ifdef USE_DUMMY_TFT
    return;
#endif
    delay(200);
    while (waitKeyPress && !check(AnyKeyPress)) vTaskDelay(10 / portTICK_PERIOD_MS);
}

void displayWarning(const String &txt, bool waitKeyPress) {
    displayRedStripe(txt, TFT_BLACK, TFT_YELLOW);
    Serial.println("WARN: " + txt);
#ifdef USE_DUMMY_TFT
    return;
#endif
    delay(200);
    while (waitKeyPress && !check(AnyKeyPress)) vTaskDelay(10 / portTICK_PERIOD_MS);
}

void displayInfo(const String &txt, bool waitKeyPress) {
    displayRedStripe(txt, TFT_WHITE, TFT_BLUE);
    Serial.println("INFO: " + txt);
#ifdef USE_DUMMY_TFT
    return;
#endif
    delay(200);
    while (waitKeyPress && !check(AnyKeyPress)) vTaskDelay(10 / portTICK_PERIOD_MS);
}

void displaySuccess(const String &txt, bool waitKeyPress) {
    displayRedStripe(txt, TFT_WHITE, TFT_DARKGREEN);
    Serial.println("SUCCESS: " + txt);
#ifdef USE_DUMMY_TFT
    return;
#endif
    delay(200);
    while (waitKeyPress && !check(AnyKeyPress)) vTaskDelay(10 / portTICK_PERIOD_MS);
}

void displayTextLine(const String &txt, bool waitKeyPress) {
    displayRedStripe(txt, getComplementaryColor2(bruceConfig.priColor), bruceConfig.priColor);
    Serial.println("MESSAGE: " + txt);
#ifdef USE_DUMMY_TFT
    return;
#endif
    delay(200);
    while (waitKeyPress && !check(AnyKeyPress)) vTaskDelay(10 / portTICK_PERIOD_MS);
}

void setPadCursor(int16_t padx, int16_t pady) {
    for (int y = 0; y < pady; y++) tft.println();
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
}

void padprintf(int16_t padx, const char *format, ...) {
    char buffer[64];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.printf("%s", buffer);
}
void padprintf(const char *format, ...) {
    char buffer[64];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    tft.setCursor(BORDER_PAD_X, tft.getCursorY());
    tft.printf("%s", buffer);
}

void padprint(const String &s, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.print(s);
}
void padprint(const char str[], int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.print(str);
}
void padprint(char c, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.print(c);
}
void padprint(unsigned char b, int base, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.print(b, base);
}
void padprint(int n, int base, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.print(n, base);
}
void padprint(unsigned int n, int base, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.print(n, base);
}
void padprint(long n, int base, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.print(n, base);
}
void padprint(unsigned long n, int base, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.print(n, base);
}
void padprint(long long n, int base, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.print(n, base);
}
void padprint(unsigned long long n, int base, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.print(n, base);
}
void padprint(double n, int digits, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.print(n, digits);
}

#ifdef ULTRA_ROUNDED_UI
// Free-standing tool lines only. Keep inline print sequences, numeric columns and logging intact.
static bool ultraToolLine(const char *s,int pad){
    if(!s || !*s || tft.getLogging() || !tft.native() || tft.getTextSize()!=FP || strchr(s,'\n') || strchr(s,'\r'))return false;
    const int y=tft.getCursorY(),x=max(34,int(pad*BORDER_PAD_X));
    const auto &f=UltraType::font(UltraFaceData::MF_PARENT_H);
    if(tft.getCursorX()>x || y<68 || y+22>tftHeight-42 || UltraMenu::width(f,s)>tftWidth-2*x)return false;
    GuitionCanvasGuard frame;
    UltraMenu::plot()=ultraPlotPx;
    tft.fillRect(x,y,tftWidth-2*x,22,bruceConfig.bgColor);
    UltraMenu::text(f,s,x,y+16,0,SparkUI::menu().text,bruceConfig.bgColor,tftWidth-2*x);
    tft.setCursor(x,y+22);
    return true;
}
#endif
void padprintln(const String &s, int16_t padx) {
#ifdef ULTRA_ROUNDED_UI
    if(ultraToolLine(UltraGerman::say(s.c_str()),padx))return;
    if (const char *de = UltraGerman::say(s.c_str()); de != s.c_str()) { padprintln(de, padx); return; } // N11
#endif
    if (s.isEmpty()) {
        tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
        tft.println(s);
        return;
    }

    String buff;
    size_t start = 0;
    int _maxCharsInLine = (tftWidth - (padx + 1) * BORDER_PAD_X) / (FP * LW);

    // automatically split into multiple lines
    while (!(buff = s.substring(start, start + _maxCharsInLine)).isEmpty()) {
        tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
        tft.println(buff);
        start += buff.length();
    }
}
void padprintln(const char str[], int16_t padx) {
#ifdef ULTRA_ROUNDED_UI
    str = UltraGerman::say(str); // N11: whole lines only, before the line is split
    if(ultraToolLine(str,padx))return;
#endif
    if (strcmp(str, "") == 0) {
        tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
        tft.println(str);
        return;
    }

    String buff;
    size_t start = 0;
    int _maxCharsInLine = (tftWidth - (padx + 1) * BORDER_PAD_X) / (FP * LW);

    // automatically split into multiple lines
    while (!(buff = String(str).substring(start, start + _maxCharsInLine)).isEmpty()) {
        tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
        tft.println(buff);
        start += buff.length();
    }
}
void padprintln(char c, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.println(c);
}
void padprintln(unsigned char b, int base, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.println(b, base);
}
void padprintln(int n, int base, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.println(n, base);
}
void padprintln(unsigned int n, int base, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.println(n, base);
}
void padprintln(long n, int base, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.println(n, base);
}
void padprintln(unsigned long n, int base, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.println(n, base);
}
void padprintln(long long n, int base, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.println(n, base);
}
void padprintln(unsigned long long n, int base, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.println(n, base);
}
void padprintln(double n, int digits, int16_t padx) {
    tft.setCursor(padx * BORDER_PAD_X, tft.getCursorY());
    tft.println(n, digits);
}

// Submenu marquee state, shared between drawSubmenu() (which computes it) and loopOptions()
// (which re-draws the selected row whenever the scroll offset is due to change).
static bool s_submenuMarqueeActive = false;  // selected label is too long and is scrolling
static uint32_t s_submenuMarqueeNextMs = 0;  // millis() at which the scroll offset next changes
static uint32_t s_submenuMarqueeStartMs = 0; // millis() when the current selection started
static int s_submenuMarqueeIndex = -1;       // selection the marquee timing belongs to
static int s_submenuViewFirst = -1;          // first visible row of the item list; -1 = not set up yet

#if defined(HAS_TOUCH)
static const int SUBMENU_MAX_ROWS = 16;
static int s_subRows = 0;                    // number of visible menu item rows
static int s_subFirst = 0;                   // option index shown in the first row
static int s_subCardX = 0, s_subCardW = 0;   // item column
static int s_subPitch = 1;                   // item height + gap
static int s_subRowY[SUBMENU_MAX_ROWS];      // top of each visible item row
static int s_subUpRow = 0, s_subDownRow = 0; // first row after a page up / page down
// First visible row needed by touch scrolling; -1 = automatic (keep the selected item visible).
// Scrolling moves whole rows only, so items are never clipped and nothing extra needs repainting.
static int s_subScrollRow = -1;
// Touch devices open submenus with nothing selected, a tap picks and activates an item in one step.
// A button/footer press shows the selection again so it can be moved and activated as usual.
static bool s_subHideSelection = false;
// The close button and touch footer are static and drawn once when the menu opens.
static bool s_submenuChromeDrawn = false;
#endif

#ifdef ULTRA_ROUNDED_UI
extern bool ultraMenuRest();
extern void ultraSlide(int direction);
extern volatile bool ultraSwipeEnabled;
extern volatile int ultraDragX, ultraDragY;
extern volatile uint32_t ultraTapSeq;
extern volatile int ultraTapX, ultraTapY;

// eigen 13d: bottom navigation of the main tile menu and the submenus, in the
// style of the case bezel: graphite capsule with an accent outline, home (clock)
// or back (arrow) as an accent pill in the middle, large chevrons at the sides.
// drag > 0 pulls the previous page, < 0 the next one (finger follows).
// E2: page state for the dots of the menu being shown (set by the caller before painting).
int ultraNavPage = 0, ultraNavPages = 1;
void ultraPaintNavArrows(bool paging, int drag, bool clock) {
    const auto &p = SparkUI::menu();
    const uint16_t body = p.surface;
    const uint16_t accent = p.focus, pullBg = p.active, pullInk = p.accent, off = 0x528A;
    const int w = tftWidth, x0 = UltraUI::navPad, x1 = w - UltraUI::navPad;
    const int y = UltraUI::navTop(tftHeight), h = UltraUI::navHeight, r = h / 2, cy = y + h / 2;
    tft.fillRoundRect(x0, y, x1 - x0, h, r, body);
    tft.drawRoundRect(x0, y, x1 - x0, h, r, accent);
    tft.drawRoundRect(x0 + 1, y + 1, x1 - x0 - 2, h - 2, r - 1, accent);
    const int m0 = UltraUI::navEdge(w, 1) + 2, m1 = UltraUI::navEdge(w, 2) - 2, cx = (m0 + m1) / 2;
    tft.fillRoundRect(m0, y + 6, m1 - m0, h - 12, (h - 12) / 2, accent);
    if (clock) {
        tft.drawCircle(cx, cy, 14, TFT_BLACK);
        tft.drawCircle(cx, cy, 13, TFT_BLACK);
        tft.drawFastVLine(cx, cy - 9, 10, TFT_BLACK);
        tft.drawFastVLine(cx + 1, cy - 9, 10, TFT_BLACK);
        tft.drawLine(cx, cy, cx + 7, cy + 4, TFT_BLACK);
        tft.drawLine(cx, cy + 1, cx + 7, cy + 5, TFT_BLACK);
    } else {
        for (int d = -1; d <= 1; d++) {
            tft.drawLine(cx - 13, cy + d, cx - 3, cy - 10 + d, TFT_BLACK);
            tft.drawLine(cx - 13, cy + d, cx - 3, cy + 10 + d, TFT_BLACK);
            tft.drawFastHLine(cx - 12, cy + d, 25, TFT_BLACK);
        }
    }
    for (int side = 0; side <= 2; side += 2) {
        const int dir = side == 0 ? -1 : 1;
        const bool pulling = (side == 0 && drag > 0) || (side == 2 && drag < 0);
        const int s0 = side == 0 ? x0 + 6 : UltraUI::navEdge(w, 2) + 4;
        const int s1 = side == 0 ? UltraUI::navEdge(w, 1) - 4 : x1 - 6;
        if (pulling) tft.fillRoundRect(s0, y + 6, s1 - s0, h - 12, (h - 12) / 2, pullBg);
        const int sx = (s0 + s1) / 2 + (side == 0 ? 4 : -4) - (pulling ? drag : 0);
        const uint16_t ink = pulling ? pullInk : (paging ? p.text : off);
        for (int t = -1; t <= 1; ++t) {
            tft.drawLine(sx + t - 6 * dir, cy - 12, sx + t + 6 * dir, cy, ink);
            tft.drawLine(sx + t - 6 * dir, cy + 12, sx + t + 6 * dir, cy, ink);
        }
    }
}

// E2b: footer with written side buttons instead of chevrons (history view: «< Spitze» «Spitze >»).
// Same capsule and the same hit zones as the arrow footer (UltraUI::navSlot).
void ultraPaintNavLabels(const char *left, const char *right) {
    ultraPaintNavArrows(false, 0, false);
    const auto &p = SparkUI::menu();
    const uint16_t body = p.surface;
    const int w = tftWidth, y = UltraUI::navTop(tftHeight), h = UltraUI::navHeight, cy = y + h / 2;
    const int l0 = UltraUI::navPad + 6, l1 = UltraUI::navEdge(w, 1) - 4;
    const int r0 = UltraUI::navEdge(w, 2) + 4, r1 = w - UltraUI::navPad - 6;
    tft.fillRoundRect(l0, y + 6, l1 - l0, h - 12, (h - 12) / 2, body);
    tft.fillRoundRect(r0, y + 6, r1 - r0, h - 12, (h - 12) / 2, body);
    ultraText(left, (l0 + l1) / 2, cy, l1 - l0 - 6, p.text, body);
    ultraText(right, (r0 + r1) / 2, cy, r1 - r0 - 6, p.text, body);
}
// Old footer with arrows: still used by the signal meter and the history view (own meaning there).
int ultraNavHitArrows(int x, int y) {
    const int slot = UltraUI::navSlot(tftWidth, tftHeight, x, y);
    if (y >= tftHeight - 90) Serial.printf("[Nav] tap %d,%d -> %d\n", x, y, slot);
    return slot;
}
// E2: one action at the bottom + page dots top right. drag is ignored (no chevrons to pull).
void ultraPaintNav(bool paging, int drag, bool clock) {
    (void)drag;
    // E5: Fussaktion frei auf Schwarz (Symbol + «Zurück»/«Uhr»), Trefferzone unverändert (pillSlot).
    // Mitte der Fusszeile laut Vorlage: hoch 460 (Leiste 428-493), quer 373 (341-405), auch im Fussbereich.
    const int w = tftWidth, y = UltraUI::navTop(tftHeight), full = tftHeight + TOUCH_FOOTER_HEIGHT;
    const int cy = w > tftHeight ? full - 37 : full - 42;
    // E5e: erst unter der letzten Kachelzeile loeschen (quer Kacheln bis y 336, vorher ab 328).
    const int clearTop = w > tftHeight ? 338 : y - 2;
    tft.fillRect(0, clearTop, w, full - clearTop, TFT_BLACK);
    UltraMenu::plot() = ultraPlotPx;
    UltraMenu::footer(w > tftHeight, clock, w / 2, cy, ultraMenuTheme());
    const int pages = paging ? max(2, ultraNavPages) : 1;
    if (pages > 1) {   // S15: gleiche Geometrie wie Kopfgrenze und Trefferzone (UltraUI::pager*)
        const bool q = w > tftHeight;
        const int n = UltraUI::dotsShown(pages), x0 = UltraUI::pagerClearX(w, q, pages);
        const int span = q ? (n - 1) * UltraUI::dotsPitch + 16 : w - UltraUI::pagerRight + 6 - x0;
        tft.fillRect(x0, UltraUI::pagerY(q) - 10, span, 20, TFT_BLACK);
        UltraMenu::pager(q, pages, ultraNavPage, ultraMenuTheme(), w);
    }
}
// Same zones for every tile menu. Taps in the lower part are logged so real
// finger positions can be read over USB ("[Nav] tap x,y -> slot").
int ultraNavHit(int x, int y) {
    const int slot = UltraUI::pillSlot(tftWidth, tftHeight, x, y, ultraNavPages);
    if (y >= tftHeight - 90 || slot == 2) Serial.printf("[Nav] tap %d,%d -> %d\n", x, y, slot);
    return slot;
}

namespace {
// E2b: tiles per page depend on the orientation (file lists in landscape: 3 wide rows).
inline bool ultraWideList(const char *title) { return tftWidth > tftHeight && title && title[0] == '/'; }
// E5: Sonderraster der Vorlage. 1 Zeilen (Design/Zifferblatt hoch), 2 Themen (2x4 / 4x2), 3 Ruheuhr (1+8 / 3x3).
inline int ultraKind(const char *title, int count = -1) {
    if (!title) return 0;
    if (!strcmp(title,"Menüschrift") || !strcmp(title,"Ziffernschrift")) return 7;
    if (!strcmp(title,"WLAN-Netze") || !strcmp(title,"BLE-Geräte")) return 5;
    if (!strcmp(title,"Datei löschen?") || !strcmp(title,"Alles löschen?")) return 6;
    if (!strcmp(title, "Design") || !strcmp(title, "Zifferblatt")) return 1;
    if (!strcmp(title, "Themen") && (count < 0 || count == SparkUI::Count - 1)) return 2;
    if (!strcmp(title, "Ruheuhr") && (count < 0 || count == SparkUI::Dims)) return 3;
    if (!strcmp(title, "Schnellzugriff") && (count < 0 || count == 6)) return 4;
    return 0;
}
inline int ultraTilesOn(const char *title) {
    switch (ultraKind(title)) {
        case 1: return tftWidth > tftHeight ? 6 : 5;
        case 2: return 8;
        case 3: return 9;
        case 5: return tftWidth>tftHeight ? 3 : 4;
        case 6: return 3;
        case 7: return 5;
        default: return UltraUI::tilesPerPage(tftWidth, tftHeight, ultraWideList(title));
    }
}

struct UltraMenuRect {
    int x, y, w, h;
    bool contains(int px, int py) const { return inRect(px, py, x, y, w, h); }
};

// The same half-open boxes drive drawing and hit tests, including the last page.
UltraMenuRect ultraTile(int slot, bool wide = false, int kind = 0) {
    const bool q = tftWidth > tftHeight;
    // Zeilenhoehe 61,6 / Schritt 69,6 (hoch), Themen 177 x 79 / Schritt 87, quer 4 x 2 bzw. 3 x 3 im Raster 458 x 263
    if (kind == 7) return {26,(q?73:80)+slot*(q?53:67),int(tftWidth)-52,q?48:62};
    if (kind == 5) return {24,(q?73:79)+slot*(q?89:86),int(tftWidth)-48,q?81:78};
    if (kind == 6) {
        const int half=(int(tftWidth)-56)/2;
        if(slot==2)return {24,82,int(tftWidth)-48,q?140:190};
        return {24+slot*(half+8),q?232:282,half,92};
    }
    if (kind == 1 && !q) return {24, 79 + (slot * 696 + 5) / 10, 362, 62};
    if (kind == 2) {
        if (!q) return {24 + (slot % 2) * 185, 79 + (slot / 2) * 87, 177, 79};
        return {22 + (slot % 4) * 1167 / 10, 73 + (slot / 4) * 136, 108, 127};
    }
    if (kind == 3) {
        if (!q) {
            if (slot == 0) return {24, 79, 362, 62};
            const int k = slot - 1;
            return {24 + (k % 2) * 185, 79 + ((k / 2 + 1) * 696 + 5) / 10, 177, 62};
        }
        return {22 + (slot % 3) * 1557 / 10, 73 + (slot / 3) * 91, 147, 82};
    }
    const auto t = UltraUI::tile(tftWidth, tftHeight, slot, wide);
    return {t.x, t.y, t.w, t.h};
}
// E5: Sonderraster zeichnen (reine Funktion in ultra_menu_ui.h, auch am PC geprueft).
bool ultraDrawSpecial(int kind, const Option &o, int slot, const UltraMenuRect &b, bool focus) {
    UltraMenu::plot() = ultraPlotPx;
    return UltraMenu::drawSpecial(kind, o.label.c_str(), o.selected, focus, slot, b.x, b.y, b.w, b.h, tftWidth > tftHeight,
                                  ultraMenuTheme(), SparkUI::themes[SparkUI::current().theme].name, SparkUI::current().face);
}

void ultraDrawNav(bool paging, int drag = 0) { ultraPaintNav(paging, drag, false); }

// Word wrap ordinary names. For long paths and identifiers, cycle complete
// fixed-width chunks on the focused tile only. No pause in the input loop.
void ultraDrawLabel(const String &source, const UltraMenuRect &b, bool focused,uint16_t ink,uint16_t bg) {
    const int room=b.w-16, pitch=26, n=source.length();
    if(ultraTextWidth(source)>room){
        const auto &f=UltraType::font(UltraFaceData::MF_PARENT_H);
        auto fits=[&](const String &v){return UltraMenu::width(f,v.c_str(),-1)<=room;};
        auto line=[&](const String &v,int y){UltraMenu::textCentre(f,v.c_str(),b.x+b.w/2,UltraMenu::baseFor(f,y),-1,ink,bg,room);};
        const int cy=b.y+b.h/2;
        if(fits(source)){line(source,cy);return;}
        if(source=="Werkseinstellungen"){line("Werks-",cy-12);line("einstellungen",cy+12);return;}
        if(source=="Einstellungen"){line("Ein-",cy-12);line("stellungen",cy+12);return;}
        for(int i=1;i<n-1;++i)if(source[i]=='-' || source[i]==' ' || source[i]=='.'){
            const int k=i+(source[i]!='.');
            String a=source.substring(0,k),z=source.substring(k);a.trim();z.trim();
            if(fits(a)&&fits(z)){line(a,cy-12);line(z,cy+12);return;}
        }
    }
    const int rows=min(4,max(1,(b.h-12)/pitch));
    int cuts[5]={}, used=0, page=0;
    const uint32_t now=millis(),elapsed=now-s_submenuMarqueeStartMs;
    const unsigned target=focused?elapsed/1800u:0;
    do {
        cuts[0]=cuts[used];
        used=0;
        while(used<rows && cuts[used]<n) {
            int end=MenuType::fit(source,cuts[used],room,true);
            if(end==cuts[used]) return;
            if(end<n && n-end<=5){
                const int dot=source.lastIndexOf('.');
                if(dot>cuts[used] && dot<end && n-dot<=6)end=dot;
                else if(n-end==1 && source[end]=='/'){
                    int k=end-1;while(k>cuts[used] && (uint8_t(source[k])&192)==128)--k;
                    if(k>cuts[used])end=k;
                }
            }
            cuts[++used]=end;
        }
        if(cuts[used]==n && page<int(target)) {
            s_submenuMarqueeStartMs=now;
            ultraDrawLabel(source,b,focused,ink,bg);
            return;
        }
    } while(page++<int(target));
    if(focused && (target || cuts[used]<n)) {
        s_submenuMarqueeActive=true;
        s_submenuMarqueeNextMs=now+(1800u-elapsed%1800u);
    }
    for(int j=0;j<used;j++) {
        String line=source.substring(cuts[j],cuts[j+1]);
        line.trim();
        if(!focused && j==used-1 && cuts[used]<n) line+="..";
        ultraText(line,b.x+b.w/2,b.y+b.h/2+(2*j+1-used)*pitch/2,room,ink,bg);
    }
}

// N6: name of the menu a group was opened from ("Weitere" exists in System, NFC and Bluetooth).
const char *s_groupName = nullptr;
String s_groupParent;
void ultraDrawSubmenu(int index, std::vector<Option> &opts, const char *title, bool partial) {
    GuitionCanvasGuard frame;
    const int count = static_cast<int>(opts.size());
    if (index < 0 || index >= count) return;
    const bool wide = ultraWideList(title);
    const int tileCount = ultraTilesOn(title);
    const int first = index - index % tileCount;
    const int pages = (count + tileCount - 1) / tileCount;
    const auto &p = SparkUI::menu();
    const bool themed = true; // E4: no Classic menu any more
    const bool newPage = !s_submenuChromeDrawn || first != s_submenuViewFirst;
    if (s_submenuMarqueeIndex != index) s_submenuMarqueeStartMs = millis();
    s_submenuMarqueeActive = false;
    if (newPage) {
        tft.fillScreen(TFT_BLACK);
        tft.setTextDatum(TL_DATUM);
        String heading = title && *title ? String(title) : ultraMenuOwner(); // tool that opened it
        if (heading.isEmpty()) heading = "Menü";
        heading.replace('\n', ' ');
        heading.replace('\r', ' ');
        ultraNavPage = first / tileCount; ultraNavPages = pages;
        const char *parent = title && title == s_groupName ? s_groupParent.c_str() : UltraMenu::parentOf(heading.c_str());
        ultraMenuHeader(UltraGerman::say(heading.c_str()),parent,pages,first / tileCount);
        ultraDrawNav(pages > 1);
        s_submenuChromeDrawn = true;
        s_submenuViewFirst = first;
        for (auto &o : opts) o.w = o.h = 0;
    }
    for (int i = first; i < min(count, first + tileCount); ++i) {
        const bool focus = index == i;
        if (!newPage && !focus && (partial || i != s_submenuMarqueeIndex)) continue;
        auto &o = opts[i];
        const int kind = ultraKind(title, count);
        const auto b = ultraTile(i - first, wide, kind);
        o.x = b.x; o.y = b.y; o.w = b.w; o.h = b.h;
        if (kind && kind<=4 && ultraDrawSpecial(kind, o, i - first, b, focus)) continue;
        const int radius = 16;
        const bool sample = o.hasColor && title &&
            i < SparkUI::Count - 1 && count == SparkUI::Count - 1 && !strcmp(title,"Themen");
        const auto &paint = sample ? SparkUI::themes[i + 1] : p;
        const uint16_t fill = focus && !themed && !sample ? 0x3923 :
                              (focus || o.selected ? paint.active : paint.surface);
        // E5: Flaeche ohne Umriss, Auswahl nur ueber die Flaeche (Vorlage); Farbkacheln behalten ihre Farbkante.
        (void)radius;
        UltraMenu::plot()=ultraPlotPx;
        UltraMenu::rr(b.x, b.y, b.w, b.h, tftWidth > tftHeight ? 21 : 24, fill, TFT_BLACK);
        if (o.hasColor && !sample) tft.drawRoundRect(b.x + 1, b.y + 1, b.w - 2, b.h - 2, 20, o.color);
        if(kind==7){
            const bool digits=!strcmp(title,"Ziffernschrift");
            const int id=i-int(digits);
            const auto &f=UltraType::menuSets[id>=0 && id<4?id:0][UltraFaceData::MF_TILE_Q];
            const int cy=b.y+b.h/2;
            UltraMenu::text(f,o.label.c_str(),b.x+15,UltraMenu::baseFor(f,cy),-1,p.text,fill,b.w-186);
            UltraMenu::textCentre(f,digits?"12:34":"Liri 12:34",b.x+b.w-101,UltraMenu::baseFor(f,cy),-1,p.secondary,fill,120);
            if(o.selected)UltraMenu::icon("check",21,b.x+b.w-33,cy-10,p.accent,fill);
            continue;
        }
        if(kind==5 && o.label.lastIndexOf('\n')>=0){
            const int cut=o.label.lastIndexOf('\n'),cy=b.y+b.h/2;
            const auto &f=UltraType::font(UltraFaceData::MF_PARENT_H);
            UltraMenu::text(MenuType::tileFont(),o.label.substring(0,cut).c_str(),b.x+16,cy-4,-1,p.text,fill,b.w-32);
            UltraMenu::text(f,o.label.c_str()+cut+1,b.x+16,cy+21,0,p.secondary,fill,b.w-32);
            continue;
        }
        if(kind==6 && i==2){ultraDrawLabel(o.label,b,false,p.text,fill);continue;}
        if(o.label=="Löschen" || (o.label.startsWith("Ja, ") && o.label.endsWith("löschen"))){
            ultraDrawLabel(o.label,b,focus,0xfc8f,fill);continue;
        }
        if (const char *ic = UltraMenu::iconFor(o.label.c_str())) {
            if (!sample && !o.hasColor && ultraTextWidth(o.label) <= b.w - (tftWidth > tftHeight ? 6 : 16)) {   // S16: wie card()
                UltraMenu::card(tftWidth > tftHeight, b.x, b.y, b.w, b.h, o.label.c_str(), ic, focus,
                                tftWidth < tftHeight && ((i - first) % 2), ultraMenuTheme(),
                                !o.enabled ? 0x8410 : (o.selected ? p.accent : 0xf7df));
                continue;
            }
        }
        if (sample) {
            const int cx=b.x+b.w/2, cy=b.y+b.h/2;
            // Three colours of the actual dial, with a check for the active design.
            ultraText(o.label,cx,cy-12,b.w-14,paint.text,fill);
            tft.fillCircle(cx-18,cy+15,6,paint.text);
            tft.fillCircle(cx,cy+15,6,paint.accent);
            tft.fillCircle(cx+18,cy+15,6,paint.secondary);
            if(o.selected)for(int d=0;d<3;++d){
                tft.drawLine(cx+33,cy+14+d,cx+37,cy+18+d,paint.accent);
                tft.drawLine(cx+37,cy+18+d,cx+46,cy+9+d,paint.accent);
            }
            continue;
        }
        if (o.hasColor && title && strcmp(title,"Farben")==0 && count==7) {
            const int cx=b.x+b.w/2, cy=b.y+b.h/2;
            ultraText(o.label,cx,cy-15,b.w-14,TFT_WHITE,fill);
            tft.fillRoundRect(cx-36,cy+4,72,22,11,o.color);
            tft.drawRoundRect(cx-36,cy+4,72,22,11,0x8410);
            continue;
        }
        if (title && strcmp(title,"Schnellzugriff")==0 && count==6) {
            const int cut=o.label.indexOf(": ");
            if(cut>0){
                const int cx=b.x+b.w/2, cy=b.y+b.h/2;
                ultraText(o.label.substring(0,cut),cx,cy-15,b.w-14,TFT_WHITE,fill);
                const String state=o.label.substring(cut+2);
                const uint16_t ink=state=="Fehler"?0xfcaa:state=="Aus"?0xbdf7:SparkUI::menu().accent;
                ultraText(state,cx,cy+15,b.w-14,ink,fill);
                continue;
            }
        }
        if (o.selected || o.hasColor)
            tft.fillRoundRect(b.x + b.w / 2 - 14, b.y + 5, 28, 4, 2, o.hasColor ? o.color : SparkUI::menu().accent);
        ultraDrawLabel(wide ? o.label : String(UltraGerman::say(o.label.c_str())),b,focus,!o.enabled ? 0x8410 : (o.selected ? p.accent : p.text),fill);
    }
    s_submenuMarqueeIndex = index;
    tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
    tft.setTextSize(FP);
}

int ultraTurnPage(const std::vector<Option> &opts, int index, int direction, int tileCount) {
    const int count = static_cast<int>(opts.size());
    const int pages = (count + tileCount - 1) / tileCount;
    int p = index / tileCount;
    for (int step = 1; step < pages; ++step) {
        p = (p + direction + pages) % pages;
        for (int i = p * tileCount; i < min(count, (p + 1) * tileCount); ++i)
            if (opts[i].enabled) return i;
    }
    return index;
}
} // namespace
#endif

/*********************************************************************
**  Function: loopOptions
**  Where you choose among the options in menu
**********************************************************************/
#ifdef ULTRA_ROUNDED_UI
// E3 · grouped module menus (table in ultra_groups.h). Shows groups, then the group's items; the
// picked item's callback runs as usual and its ORIGINAL index is returned, so the Bruce menu code
// is unchanged. Back rule: Back in a group → top level with that group selected; after an action
// the caller rebuilds its menu at once (< 1.5 s) and we reopen the same group with the same item.
// Title tap: optional action for the menu being shown (Schnellzugriff: Akku im Kopf).
std::function<void()> ultraTitleTap;
static bool s_groupPass = false;
// E3c · Back rule for plain lists: an item ran and the caller reopens the same list (same title and
// size) within 1.5 s with index 0 → the item stays selected (e.g. GPS › Aufzeichnungen › Back).
static struct { String title; int index = 0, count = 0; uint32_t at = 0; } s_itemResume;
static struct { String title; int group = -1, item = 0, top = 0; uint32_t at = 0; } s_groupResume;
static int ultraGroupedOptions(std::vector<Option> &options, const UltraGroups::Table &t, const char *title, int index) {
    const int n = static_cast<int>(options.size());
    std::vector<int> gid(n), count(t.groupCount, 0);
    for (int i = 0; i < n; ++i) {
        gid[i] = UltraGroups::groupOf(t, options[i].label.c_str());
        if (gid[i] >= 0) ++count[gid[i]];
    }
    // Top level: direct items in their original order, then the groups in table order ("Weitere"
    // last). A group with one member shows that item directly at the group's place.
    struct Entry { int orig, group; };
    std::vector<Entry> entries;
    for (int i = 0; i < n; ++i)
        if (gid[i] == UltraGroups::direct) entries.push_back({i, -1});
    for (int g = 0; g < t.groupCount; ++g) {
        if (count[g] > 1) { entries.push_back({-1, g}); continue; }
        for (int i = 0; i < n && count[g] == 1; ++i)
            if (gid[i] == g) { gid[i] = UltraGroups::direct; entries.push_back({i, -1}); break; }
    }
    if (entries.empty()) return -1;
    const bool resume = s_groupResume.at && millis() - s_groupResume.at < 1500 && s_groupResume.title == title;
    int topSel = resume ? s_groupResume.top : 0, openGroup = resume ? s_groupResume.group : -1;
    int itemSel = resume ? s_groupResume.item : 0;
    s_groupResume.at = 0;
    if (!resume && index > 0 && index < n) {
        for (int e = 0; e < (int)entries.size(); ++e)
            if (entries[e].orig == index || (entries[e].group >= 0 && entries[e].group == gid[index])) topSel = e;
    }
    if (topSel >= (int)entries.size()) topSel = 0;
    auto remember = [&](int group, int item) {
        s_groupResume.title = title; s_groupResume.group = group; s_groupResume.item = item;
        s_groupResume.top = topSel; s_groupResume.at = millis();
    };
    while (true) {
        if (openGroup < 0) {
            std::vector<Option> top;
            for (auto &e : entries) {
                if (e.orig >= 0) top.push_back(options[e.orig]);
                else top.emplace_back(String(t.groups[e.group]), std::function<void()>());
            }
            s_groupPass = true;
            const int sel = loopOptions(top, MENU_TYPE_SUBMENU, title, topSel);
            s_groupPass = false;
            if (sel < 0 || sel >= (int)entries.size()) return -1;
            topSel = sel;
            if (entries[sel].orig >= 0) { remember(-1, 0); return entries[sel].orig; } // already ran
            if (returnToMenu || ultraStopping()) return -1;
            openGroup = entries[sel].group;
            itemSel = 0;
        }
        std::vector<Option> sub;
        std::vector<int> map;
        for (int i = 0; i < n; ++i)
            if (gid[i] == openGroup) { sub.push_back(options[i]); map.push_back(i); }
        if (sub.empty()) { openGroup = -1; continue; }
        s_groupName = t.groups[openGroup];
        s_groupParent = title;
        if (s_groupParent.indexOf(" (") > 0) s_groupParent = s_groupParent.substring(0, s_groupParent.indexOf(" ("));
        const int s = loopOptions(sub, MENU_TYPE_SUBMENU, t.groups[openGroup], min(itemSel, (int)sub.size() - 1));
        if (s < 0 || s >= (int)sub.size()) {
            if (returnToMenu || ultraStopping()) return -1;
            openGroup = -1; // Back → top level, group stays selected
            continue;
        }
        remember(openGroup, s);
        return map[s];
    }
}
#endif

int loopOptions(
    std::vector<Option> &options, uint8_t menuType, const char *subText, int index, bool interpreter,
    bool letterShortcuts, uint16_t pageJumpSize, bool border, bool compact
) {
    if (options.empty()) return -1;
#ifdef ULTRA_ROUNDED_UI
    if (menuType == MENU_TYPE_SUBMENU && !s_groupPass && !ultraStopping()) {
        if (const auto *table = UltraGroups::find(subText)) return ultraGroupedOptions(options, *table, subText, index);
    }
    s_groupPass = false; // only the group list itself bypasses; nested menus group again
    // Title tap belongs to the menu that set it; nested menus get none.
    std::function<void()> titleTap;
    titleTap.swap(ultraTitleTap);
#endif
    // Submenus and regular (non-compact) menus use the menu from drawSubmenu()
    // Compact menus and the main menu keep the plain drawOptions().
#ifdef ULTRA_ROUNDED_UI
    if(ultraStopping())return -1;
    struct MenuLevel {
        MenuLevel(){++ultraDepth;ultraChildBack=false;}
        ~MenuLevel(){--ultraDepth;}
    } level;
    UltraFrameScope menuFrame(false,nullptr);
    const int listCount=(int)options.size();   // M2: a tool may refill this very vector before we return
    compact=false; // context menus use the same safe tiles and hit targets
#endif
    const bool itemList = menuType == MENU_TYPE_SUBMENU || (menuType == MENU_TYPE_REGULAR && !compact);
#ifdef ULTRA_ROUNDED_UI
    // Save before overriding it, including when a child is opened by another menu.
    const bool prevTouchZoneOutsideFooterEnabled = touchZoneOutsideFooterEnabled;
    int lastDrag = 0, slideDir = 0;
    uint32_t dragAt = 0;
#endif

    // Tap an item to select it, tap it again to enter it (see the tap handling below).
    bool useTapToSelect = menuType == MENU_TYPE_REGULAR || menuType == MENU_TYPE_SUBMENU ||
                          (bruceConfig.mainMenuStyle == MAIN_MENU_GRID && menuType == MENU_TYPE_MAIN);
    if (itemList) {
        useTapToSelect = false;
#if defined(HAS_TOUCH)
        touchZoneOutsideFooterEnabled = false;
#else
        touchZoneOutsideFooterEnabled = true;
#endif
    }

    // E-paper: partial refreshes leave ghosts of the previous screen behind. Entering (or
    // coming back to) the main menu or a submenu repaints the whole glass once instead;
    // the screen itself is cleared by drawMainBorder() below. No-op on other displays.
    if (menuType == MENU_TYPE_MAIN || menuType == MENU_TYPE_SUBMENU) epaperRequestFullRefresh();

#ifndef ULTRA_ROUNDED_UI
    bool prevTouchZoneOutsideFooterEnabled = touchZoneOutsideFooterEnabled;
#endif
    if (useTapToSelect) touchZoneOutsideFooterEnabled = false;

    auto findFirstEnabled = [&]() -> int {
        for (size_t i = 0; i < options.size(); i++) {
            if (options[i].enabled) return static_cast<int>(i);
        }
        return -1;
    };

    auto findNextEnabled = [&](int start, int step) -> int {
        if (options.empty()) return -1;
        int size = static_cast<int>(options.size());
        int idx = start;
        for (int i = 0; i < size; i++) {
            idx = (idx + step + size) % size;
            if (options[idx].enabled) return idx;
        }
        return -1;
    };

#ifdef ULTRA_ROUNDED_UI
    if (itemList && index == 0 && s_itemResume.at && millis() - s_itemResume.at < 1500 &&
        s_itemResume.title == (subText ? subText : "") && s_itemResume.count == (int)options.size())
        index = s_itemResume.index;
    s_itemResume.at = 0;
#endif
    if (index < 0 || index >= static_cast<int>(options.size())) index = 0;
    if (!options[index].enabled) {
        int firstEnabled = findFirstEnabled();
        if (firstEnabled < 0) {
#ifdef ULTRA_ROUNDED_UI
            touchZoneOutsideFooterEnabled = prevTouchZoneOutsideFooterEnabled;
#endif
            return -1;
        }
        index = firstEnabled;
    }

    Opt_Coord coord;
    bool redraw = true;
    bool exit = false;
    int menuSize = options.size();
    int devModeCounter = 0;
    static unsigned long _clock_bat_timer = millis();
    if (options.size() > MAX_MENU_SIZE) { menuSize = MAX_MENU_SIZE; }
    if (index > 0 && !compact) {
        if (border)
            tft.fillRoundRect(
                tftWidth * 0.10,
                tftHeight / 2 - menuSize * (FM * 8 + 4) / 2 - 5,
                tftWidth * 0.8,
                (FM * 8 + 4) * menuSize + 10,
                5,
                bruceConfig.bgColor
            );
        else
            tft.fillRoundRect(
                BORDER_OFFSET_FROM_SCREEN_EDGE,
                BORDER_OFFSET_FROM_SCREEN_EDGE,
                tftWidth - 2 * BORDER_OFFSET_FROM_SCREEN_EDGE,
                tftHeight - BORDER_OFFSET_FROM_SCREEN_EDGE - BORDER_OFFSET_BOTTOM,
                5,
                bruceConfig.bgColor
            );
    }
    if (index >= options.size()) index = 0;
#ifdef ULTRA_ROUNDED_UI
    uint32_t seenTap = ultraTapSeq; // A4: a tap while a page turns is kept
#endif
    bool firstRender = true;
    bool tapActivate = false; // A touch tap on an item, activate it like pressing Enter/SEL
    unsigned long menuOpenTs =
        0; // timestamp when this menu was first rendered (per-invocation, not shared across nested menus)
#if defined(HAS_TOUCH)
    bool showEscButton = useTapToSelect && menuType == MENU_TYPE_REGULAR;
    // Submenu touch state - one "touch" = samples less than 250 ms apart.
    uint32_t subLastTouchMs = 0;
    int subPrevIndex = -1;         // selection at the last redraw (detects selection changes made by buttons)
    s_subScrollRow = -1;           // start with the view following the selection
    s_subHideSelection = itemList; // touch: nothing is selected until a button press moves the selection
#endif
#ifdef ULTRA_ROUNDED_UI
    if (itemList) {
        inputLock();
        touchPoint.Clear();
        SelPress = false;
        NextPagePress = false; PrevPagePress = false;
        ultraSwipeEnabled = true;
        inputUnlock();
        s_subHideSelection = false;
        s_submenuMarqueeActive = false;
        s_pageUpVisible = s_pageDownVisible = false;
    } else
#endif
    if (!compact) drawMainBorder();
    while (1) {
        // Check for shutdown before drawing menu to avoid drawing a black bar on the screen
        if (exit) break;
#ifdef ULTRA_ROUNDED_UI
        if(ultraStopping()){index=-1;break;}
        if(ultraShowAlarm()){firstRender=redraw=true;}
        if (itemList && ultraMenuRest()) {
            inputLock();
            touchPoint.Clear();
            NextPagePress = false; PrevPagePress = false;
            SelPress = false; PrevPress = false; NextPress = false; UpPress = false; DownPress = false; EscPress = false;
            AnyKeyPress = false;
            ultraSwipeEnabled = true;
            touchZoneOutsideFooterEnabled = false;
            inputUnlock();
            tapActivate = false;
            lastDrag = slideDir = 0;
            firstRender = redraw = true;
        }
        if (index < 0 || index >= static_cast<int>(options.size())) {
            index = -1;
            break;
        }
#endif
        if (menuType == MENU_TYPE_MAIN) {
            checkReboot();
            if (devModeCounter >= 5 && !bruceConfig.devMode) {
                bruceConfig.setDevMode(true);
                displayInfo("Dev Mode Enabled", true);
            }
            if (millis() - _clock_bat_timer > 30000) {
                _clock_bat_timer = millis();
                drawStatusBar(); // update clock and battery status each 30s
            }
        }

        if (redraw) {
            menuOptionType = menuType; // updates menutype to the remote controller
            menuOptionLabel = subText;
            // update the hovered
            for (auto &opt : options) opt.hovered = false;
            options[index].hovered = true;

            bool renderedByLambda = false;
#ifdef ULTRA_ROUNDED_UI
            if(!itemList)
#endif
            if (options[index].hover)
                renderedByLambda = options[index].hover(options[index].hoverPointer, true);

            if (!renderedByLambda) {
                if (itemList) {
                    if (firstRender) {
                        s_submenuMarqueeIndex = -1; // restart marquee for a freshly opened menu
                        s_submenuViewFirst = -1;    // and place the view again
#if defined(HAS_TOUCH)
                        s_submenuChromeDrawn =
                            false; // the screen was cleared: draw close button/footer again
#endif
                    }
#if defined(HAS_TOUCH)
                    if (index != subPrevIndex) {
                        if (subPrevIndex >=
                            0) { // buttons/encoder/footer moved the selection: show it and its row
                            s_subHideSelection = false;
                            s_subScrollRow = -1;
                        }
                        subPrevIndex = index;
                    }
#endif
#ifdef ULTRA_ROUNDED_UI
                    if (slideDir) ultraSlide(slideDir);
#endif
                    drawSubmenu(index, options, subText);
#ifdef ULTRA_ROUNDED_UI
                    if (slideDir) ultraSlide(0);
                    else seenTap = ultraTapSeq;
                    slideDir = 0;
#endif
                } else
                    coord = drawOptions(
                        index,
                        options,
                        bruceConfig.priColor,
                        bruceConfig.secColor,
                        bruceConfig.bgColor,
                        firstRender,
                        border,
                        compact
                    );
            }
#ifdef ULTRA_ROUNDED_UI
            ultraPublish(options,menuOptionLabel,index);
#endif
            if (firstRender) menuOpenTs = millis();
            firstRender = false;
            redraw = false;
        }

        // Submenu marquee: the selected label scrolls over time, so repaint just that item
        // each time the scroll offset is due to change (no full-screen redraw / flicker).
        if (itemList && !redraw && s_submenuMarqueeActive &&
            static_cast<int32_t>(millis() - s_submenuMarqueeNextMs) >= 0) {
            drawSubmenu(index, options, subText, true);
        }

#if defined(HAS_TOUCH)
        if (itemList) {
#ifdef ULTRA_ROUNDED_UI
            // Read the release as one event so coordinates cannot change mid-hit-test.
            const int dragX = ultraDragX, dragY = ultraDragY;
            const int axis = abs(dragX) >= abs(dragY) ? dragX : dragY;
            const int drag = max(-9, min(9, axis / 5));
            if ((int)options.size() > ultraTilesOn(subText) && drag != lastDrag &&
                (drag == 0 || millis() - dragAt >= 32)) {
                // E2: no chevrons any more, nothing to repaint while the finger drags.
                lastDrag = drag;
                dragAt = millis();
            }

            if (touchPoint.pressed || seenTap != ultraTapSeq || NextPagePress || PrevPagePress) {
                inputLock();
                const bool live = touchPoint.pressed;
                const bool tapped = live || seenTap != ultraTapSeq;
                const int tx = live ? touchPoint.x : ultraTapX, ty = live ? touchPoint.y : ultraTapY;
                seenTap = ultraTapSeq;
                int dir = NextPagePress ? 1 : (PrevPagePress ? -1 : 0);
                NextPagePress = false; PrevPagePress = false;
                touchPoint.pressed = false;
                AnyKeyPress = false;
                inputUnlock();
                if (!dir && tapped && titleTap && ty < UltraUI::listTop - 2 &&
                    UltraUI::pillSlot(tftWidth, tftHeight, tx, ty, ultraNavPages) != 2) {
                    titleTap(); // E3: e.g. Schnellzugriff "Akku 92 %" → Verlauf
                    if (returnToMenu || ultraStopping()) { index = -1; break; }
                    s_submenuChromeDrawn = false;
                    redraw = true;
                    continue;
                }
                if (!dir && tapped) {
                    const int nav = ultraNavHit(tx, ty);
                    if (nav == 1) {
                        // L3: the "Zurück" pill pops exactly one menu level (like hardware Esc).
                        // Only the live session overlay (watch face over a running tool, mode==1)
                        // steps through its own layers; any other state must not trap the menu.
                        if(ultraOverlayActive() && ultraBack()) continue;
                        index = -1;
                        break;
                    }
                    if (nav == 0) dir = -1;
                    else if (nav == 2) dir = 1;
                    else {
                        const int tileCount = ultraTilesOn(subText);
                        int first = index - index % tileCount;
                        for (int pos = first; pos < min(int(options.size()), first + tileCount); ++pos) {
                            if (options[pos].enabled && options[pos].contain(tx, ty)) {
                                index = pos;
                                tapActivate = true;
                                break;
                            }
                        }
                    }
                }
                if (dir) {
                    const int target = ultraTurnPage(options, index, dir, ultraTilesOn(subText));
                    if (target != index) slideDir = dir;
                    index = target;
                    lastDrag = 0;
                    redraw = true; // E2: the new page repaints pill and dots
                    continue;
                }
                if (tapActivate) {
                    // A simultaneous BOOT event must never move to a different target.
                    check(PrevPress);
                    check(NextPress);
                    check(UpPress);
                    check(DownPress);
                    check(SelPress);
                }
            }
#else
            if (touchPoint.pressed) {
                const uint32_t now = millis();
                const bool fresh = now - subLastTouchMs > 250; // only the first sample of a touch
                subLastTouchMs = now;
                const int tx = touchPoint.x, ty = touchPoint.y;
                touchPoint.pressed = false; // consumed here, skip the generic handlers below

                if (fresh) {
                    if (inRect(tx, ty, CLOSE_BTN_X, CLOSE_BTN_Y, CLOSE_BTN_W, CLOSE_BTN_H)) {
                        EscPress = true;
                    } else if (
                        s_pageUpVisible && inRect(tx, ty, s_pageUpX, s_pageUpY, s_pageUpW, s_pageUpH)
                    ) {
                        s_subScrollRow = s_subUpRow; // one page up
                        redraw = true;
                    } else if (
                        s_pageDownVisible &&
                        inRect(tx, ty, s_pageDownX, s_pageDownY, s_pageDownW, s_pageDownH)
                    ) {
                        s_subScrollRow = s_subDownRow; // one page down
                        redraw = true;
                    } else if (tx >= s_subCardX && tx < s_subCardX + s_subCardW) {
                        for (int r = 0; r < s_subRows; r++) {
                            const int idx = s_subFirst + r;
                            if (idx >= static_cast<int>(options.size())) break;
                            if (ty >= s_subRowY[r] && ty < s_subRowY[r] + s_subPitch) {
                                if (options[idx].enabled) {
                                    // A tap selects and activates in one step, through the same code as the
                                    // SEL button below. SelPress is not used: the input task clears the
                                    // button flags every cycle, so it could be gone before it is checked. No
                                    // redraw first the action replaces the screen anyway.
                                    index = idx;
                                    tapActivate = true;
                                }
                                break;
                            }
                        }
                    }
                }
            }
#endif
        }
        // Tap the "[ x ]" close button to fire EscPress, same as the top-left zone used to.
        if (showEscButton && touchPoint.pressed &&
            inRect(touchPoint.x, touchPoint.y, CLOSE_BTN_X, CLOSE_BTN_Y, CLOSE_BTN_W, CLOSE_BTN_H)) {
            EscPress = true;
            touchPoint.pressed = false;
        }
        // Grid page-up/page-down tap zone (right edge strip) — needed because tap-to-select can
        // only ever reach cells that are actually on screen, unlike Prev/Next which auto-scroll.
        if (useTapToSelect && touchPoint.pressed && menuType == MENU_TYPE_MAIN && mainMenuGridColumns > 1 &&
            gridPageTapHandler) {
            int newIndex;
            if (gridPageTapHandler(touchPoint.x, touchPoint.y, index, newIndex)) {
                index = newIndex;
                redraw = true;
                touchPoint.pressed = false;
            }
        }
        if (touchPoint.pressed) {
            if (s_pageUpVisible &&
                inRect(touchPoint.x, touchPoint.y, s_pageUpX, s_pageUpY, s_pageUpW, s_pageUpH)) {
                index = s_pageUpTargetIndex;
                redraw = true;
                touchPoint.pressed = false;
            } else if (
                s_pageDownVisible &&
                inRect(touchPoint.x, touchPoint.y, s_pageDownX, s_pageDownY, s_pageDownW, s_pageDownH)
            ) {
                index = s_pageDownTargetIndex;
                redraw = true;
                touchPoint.pressed = false;
            }
        }
        // Tap-to-select: a tap on a different item just selects it (redraw); a second tap on the
        // item that's already selected fires SelPress to execute it, same as the physical button.
        if (useTapToSelect && touchPoint.pressed) {
            for (size_t i = 0; i < options.size(); i++) {
                if (options[i].enabled && options[i].contain(touchPoint.x, touchPoint.y)) {
                    if (static_cast<int>(i) == index) SelPress = true;
                    else {
                        index = static_cast<int>(i);
                        redraw = true;
                    }
                    break;
                }
            }
            touchPoint.pressed = false;
        }
#endif

        // handleSerialCommands(); // always use serial task for it
#ifdef HAS_KEYBOARD
        if (menuType == MENU_TYPE_MAIN && checkShortcutPress()) break;

        if (letterShortcuts) {
            char pressed_letter = checkLetterShortcutPress();
            if (pressed_letter > 0) {
                char pl = tolower(pressed_letter);
                int size = static_cast<int>(options.size());
                // start right after the current item so repeated presses cycle through duplicates
                int start = (tolower(options[index].label.c_str()[0]) == pl) ? index + 1 : 0;
                for (int i = 0; i < size; i++) {
                    int idx = (start + i) % size;
                    if (options[idx].enabled && tolower(options[idx].label.c_str()[0]) == pl) {
                        index = idx;
                        redraw = true;
                        break;
                    }
                }
            }
        }
#endif

#ifdef ULTRA_ROUNDED_UI
        if (!itemList && pageJumpSize > 0) {
#else
        if (pageJumpSize > 0) {
#endif
            if (check(NextPagePress)) {
                index += pageJumpSize;
                if (index >= static_cast<int>(options.size())) index = static_cast<int>(options.size()) - 1;
                redraw = true;
            }
            if (check(PrevPagePress)) {
                index -= pageJumpSize;
                if (index < 0) index = 0;
                redraw = true;
            }
        }

        if (menuType == MENU_TYPE_REGULAR && !itemList) {
            String txt = options[index].label;
            displayScrollingText(txt, coord, true);
        }
#ifdef HAS_3_BUTTONS
        if (EscPress && PrevPress) EscPress = false;
#endif
        if (menuType != MENU_TYPE_MAIN && check(EscPress)) {
            index = -1;
            break;
        }
        if (menuType == MENU_TYPE_MAIN && mainMenuGridColumns > 1 &&
            mainMenuGridColumns < static_cast<int>(options.size())) {
            int rowStep = 0;
            if (check(UpPress)) rowStep = -1;
            else if (check(DownPress)) rowStep = 1;

            if (rowStep != 0) {
                int size = static_cast<int>(options.size());
                int cols = mainMenuGridColumns;
                int rows = (size + cols - 1) / cols;
                int col = index % cols;
                int row = index / cols + rowStep;

                if (row < 0) row = rows - 1;
                else if (row >= rows) row = 0;

                int idx = row * cols + col;
                if (idx >= size) idx = size - 1; // the last row can be shorter than the others
                if (options[idx].enabled) index = idx;

                devModeCounter = 0;
                redraw = true;
            }
        }

#if defined(HAS_TOUCH)
        // Nothing is highlighted yet on touch devices, the first Prev/Next/Up/Down press only shows the
        // selection (on the item the menu opened with), so the press that moved it away from the first item
        // is not wasted.
        if (itemList && s_subHideSelection && (PrevPress || NextPress || UpPress || DownPress)) {
            check(PrevPress);
            check(NextPress);
            check(UpPress);
            check(DownPress);
            s_subHideSelection = false;
            s_subScrollRow = -1;
            redraw = true;
        }
#endif
#ifdef HAS_ENCODER
        int32_t rotarySteps = drainRotarySteps();
        if (rotarySteps != 0) {
            check(PrevPress);
            check(NextPress);
            check(UpPress);
            check(DownPress);
            devModeCounter = 0;
            while (rotarySteps > 0) {
                int prevEnabled = findNextEnabled(index, -1);
                if (prevEnabled < 0) break;
                index = prevEnabled;
                rotarySteps--;
                redraw = true;
            }
            while (rotarySteps < 0) {
                int nextEnabled = findNextEnabled(index, +1);
                if (nextEnabled < 0) break;
                if (!bruceConfig.devMode && nextEnabled <= index) devModeCounter++;
                index = nextEnabled;
                rotarySteps++;
                redraw = true;
            }
            vTaskDelay(4 / portTICK_PERIOD_MS);
            PrevPress = false;
            NextPress = false;
            UpPress = false;
            DownPress = false;
        } else
#endif
        {
            if (PrevPress || check(UpPress)) {
                devModeCounter = 0;
#ifdef HAS_KEYBOARD
                check(PrevPress);
                int prevEnabled = findNextEnabled(index, -1);
                if (prevEnabled >= 0) index = prevEnabled;
                redraw = true;
#else
                long _tmp = millis();
#if !defined(HAS_ENCODER) && !defined(HAS_1_BUTTON) // eigen: 1-button Prev is a pulse, no hold-to-exit wait
                LongPress = true;
                while (PrevPress && menuType != MENU_TYPE_MAIN) {
                    if (millis() - _tmp > 200)
                        tft.drawArc(
                            tftWidth / 2,
                            tftHeight / 2,
                            25,
                            15,
                            0,
                            360 * (millis() - (_tmp + 200)) / 500,
                            getColorVariation(bruceConfig.priColor),
                            bruceConfig.bgColor
                        );
                    vTaskDelay(10 / portTICK_RATE_MS);
                }
                tft.drawArc(
                    tftWidth / 2, tftHeight / 2, 25, 15, 0, 360, bruceConfig.bgColor, bruceConfig.bgColor
                );
                LongPress = false;
#endif
                if (millis() - _tmp > 700) { // longpress detected to exit
                    index = -1;
                    break;
                } else {
                    check(PrevPress);
                    int prevEnabled = findNextEnabled(index, -1);
                    if (prevEnabled >= 0) index = prevEnabled;
                    redraw = true;
                }
#endif
            }
            /* DW Btn to next item */
            if (check(NextPress) || check(DownPress)) {
                int nextEnabled = findNextEnabled(index, +1);
                if (nextEnabled >= 0) {
                    if (!bruceConfig.devMode && nextEnabled <= index) devModeCounter++;
                    index = nextEnabled;
                }
                redraw = true;
            }
            vTaskDelay(10 / portTICK_PERIOD_MS);
        }

        /* Select and run function
        forceMenuOption is set by a SerialCommand to force a selection within the menu
        */
        // Prevent immediate selection if the SEL button was already being held when the menu opened.
        // Allow a short grace period for the user to release the button first.
        static const unsigned long MENU_SELECT_IGNORE_MS = 250; // ms to ignore SEL after menu opens

        if (forceMenuOption >= 0 || tapActivate ||
            (millis() - menuOpenTs > MENU_SELECT_IGNORE_MS && check(SelPress))) {
            tapActivate = false;
#ifdef ULTRA_ROUNDED_UI
            int chosen = index;
#else
            uint16_t chosen = index;
#endif
            if (forceMenuOption >= 0) {
                chosen = forceMenuOption;
                forceMenuOption = -1; // reset SerialCommand navigation option
                Serial.print("Forcely ");
            }
            if (chosen >= options.size() || !options[chosen].enabled) continue;
            Serial.println("Selected: " + String(options[chosen].label));
#ifdef ULTRA_ROUNDED_UI
            // A callback may replace the options vector that owns the function object.
            // Keep it alive until it returns, and restore the normal input map first.
            ultraHideMenu();
            auto operation = options[chosen].operation;
            if (itemList) {
                inputLock();
                ultraSwipeEnabled = false;
                touchZoneOutsideFooterEnabled = prevTouchZoneOutsideFooterEnabled;
                touchPoint.Clear();
                inputUnlock();
            }
            index = chosen;
            if (operation) {
                // The selected callback is a session until it opens a menu itself.
                UltraFrameScope toolFrame(true, options[chosen].label.c_str());
                operation();
            }
#else
            options[chosen].operation();
#endif
            break;
        }
        // interpreter_start -> running the interpreter
        // interpreter -> loopOptions helper inside the Javascript
        if (interpreter_state > 0 && !interpreter) { break; }
    }

    RotaryNetSteps = 0; // reset rotary steps to avoid unexpected jumps in the next menu
#if defined(HAS_TOUCH)
    s_pageUpVisible = false;
    s_pageDownVisible = false;
    s_subScrollRow = -1;
    s_subHideSelection = false;
#endif
#ifdef ULTRA_ROUNDED_UI
    if(index<0 && !ultraStopping())ultraChildBack=ultraDepth>ultraBaseDepth;   // M2: «Kabel» is a module list one level deeper
    if(itemList && ultraDepth==ultraBaseDepth)ultraItemRan=index>=0;
    if(index>=0 && itemList && !ultraStopping()){
        s_itemResume.title=subText?subText:""; s_itemResume.index=index;
        s_itemResume.count=listCount; s_itemResume.at=millis();
    }
    ultraHideMenu();
    if (itemList) ultraSwipeEnabled = false;
#endif
    touchZoneOutsideFooterEnabled = prevTouchZoneOutsideFooterEnabled;
    return index;
}

/***************************************************************************************
** Function name: progressHandler
** Description:   Função para manipular o progresso da atualização
** Dependencia: prog_handler =>>    0 - Flash, 1 - LittleFS
***************************************************************************************/
void progressHandler(int progress, size_t total, const String &message) {
#ifdef ULTRA_ROUNDED_UI
    if(!total)return;
    GuitionCanvasGuard frame;
    const int track=tftWidth-104;
    int filled=int(uint64_t(track)*min(size_t(max(progress,0)),total)/total);
    tft.fillRoundRect(52,tftHeight-47,track,12,6,SparkUI::menu().surface);
    if(filled>0)tft.fillRoundRect(52,tftHeight-47,filled,12,6,SparkUI::menu().accent);
    if(progress==0)displayRedStripe(message,TFT_WHITE,SparkUI::menu().accent);
    return;
#endif
    int barHeight = LH * FP + 5;
    int barY = tftHeight - barHeight - BORDER_PAD_Y;
    int barWidth = map(progress, 0, total, 0, tftWidth - 4 * BORDER_PAD_X);
    if (barWidth < 3) {
        tft.fillRect(
            BORDER_OFFSET_FROM_SCREEN_EDGE + 1,
            STATUS_BAR_HEIGHT - 3,
            tftWidth - 2 * (BORDER_OFFSET_FROM_SCREEN_EDGE + 1),
            tftHeight - STATUS_BAR_HEIGHT - BORDER_OFFSET_BOTTOM,
            bruceConfig.bgColor
        );
        tft.drawRect(
            2 * BORDER_PAD_X, barY - 2, tftWidth - 4 * BORDER_PAD_X, barHeight + 4, bruceConfig.priColor
        );
        displayRedStripe(message, TFT_WHITE, bruceConfig.priColor);
    }
    tft.fillRect(2 * BORDER_PAD_X, barY, barWidth, barHeight, bruceConfig.priColor);
}

/***************************************************************************************
** Function name: drawOptions
** Description:   Função para desenhar e mostrar as opçoes de contexto
***************************************************************************************/
Opt_Coord drawOptions(
    int index, std::vector<Option> &options, uint16_t fgcolor, uint16_t selcolor, uint16_t bgcolor,
    bool firstRender, bool border, bool compact
) {
    static int last_index = 0;
    static int last_init = -1;

    Opt_Coord coord;

    // Regular menus use the same item list as submenus (gradient rows, marquee, touch scrolling, page
    // buttons). Only compact context menus keep the plain text list below.
    if (!compact) {
        if (firstRender) {
            s_submenuViewFirst = -1;
#if defined(HAS_TOUCH)
            s_submenuChromeDrawn = false;
#endif
        }
        drawSubmenu(index, options, "", false);
        return coord;
    }

    int rowHeightPx = FM * LH + 4;
    int32_t margin = 10; // matches Launcher's tftHeight-20 (10px top+bottom) for both border states
    int fitRows = (tftHeight - 2 * margin) / rowHeightPx;
    // Compact context menus sit over their caller's screen; keep them small
    // even when there are many actions. The existing paging handles the rest.
    if (compact && fitRows > 5) fitRows = 5;
    if (fitRows < 1) fitRows = 1;

    int arraySize = static_cast<int>(options.size());
    bool needsPaging = arraySize > fitRows;
#if defined(HAS_TOUCH)
    bool touchPaging = needsPaging;
#else
    bool touchPaging = false;
#endif

    struct SubmenuPage {
        int start;
        int count;
        bool pageUp;
        bool pageDown;
    };
    std::vector<SubmenuPage> pages;
    int maxRowsAcrossPages = 0;
    if (needsPaging) {
        int remaining = arraySize;
        int pageStart = 0;
        while (remaining > 0) {
            bool hasUp = touchPaging && !pages.empty();
            int maxOptions = fitRows - (hasUp ? 1 : 0);
            if (maxOptions < 1) maxOptions = 1;
            int count = remaining < maxOptions ? remaining : maxOptions;
            bool hasDown = false;
            if (touchPaging) {
                hasDown = remaining > count;
                if (hasDown) {
                    int maxWithDown = fitRows - (hasUp ? 1 : 0) - 1;
                    if (maxWithDown < 1) maxWithDown = 1;
                    count = count < maxWithDown ? count : maxWithDown;
                    if (count >= remaining) hasDown = false;
                }
            }
            pages.push_back({pageStart, count, hasUp, hasDown});
            int rowsForThisPage = count + (hasUp ? 1 : 0) + (hasDown ? 1 : 0);
            if (rowsForThisPage > maxRowsAcrossPages) maxRowsAcrossPages = rowsForThisPage;
            pageStart += count;
            remaining -= count;
        }
    }
    if (pages.empty()) pages.push_back({0, arraySize < fitRows ? arraySize : fitRows, false, false});

    int currentPage = 0;
    for (size_t p = 0; p < pages.size(); ++p) {
        currentPage = static_cast<int>(p);
        if (index >= pages[p].start && index < pages[p].start + pages[p].count) break;
    }
    int init = pages[currentPage].start;
    int menuSize = pages[currentPage].count;
    if (menuSize < 1) menuSize = 1;
    bool showPageUp = pages[currentPage].pageUp;
    bool showPageDown = pages[currentPage].pageDown;

#if defined(HAS_TOUCH)
    s_pageUpVisible = false;
    s_pageDownVisible = false;
    if (showPageUp) s_pageUpTargetIndex = pages[currentPage - 1].start;
    if (showPageDown) s_pageDownTargetIndex = pages[currentPage + 1].start;
#endif

    int totalRows = needsPaging ? maxRowsAcrossPages : menuSize;
    if (totalRows < 1) totalRows = 1;
    int32_t boxX = border ? tftWidth * 0.10 : BORDER_OFFSET_FROM_SCREEN_EDGE;
    int32_t boxW = border ? tftWidth * 0.8 : tftWidth - 2 * BORDER_OFFSET_FROM_SCREEN_EDGE;
    int32_t contentTopY = border ? tftHeight / 2 - totalRows * rowHeightPx / 2 : margin;
    int32_t boxTopY = border ? contentTopY - BORDER_OFFSET_FROM_SCREEN_EDGE : BORDER_OFFSET_FROM_SCREEN_EDGE;
    int32_t boxH = border ? rowHeightPx * totalRows + 10
                          : tftHeight - BORDER_OFFSET_FROM_SCREEN_EDGE - BORDER_OFFSET_BOTTOM;

    // Uncomment to update the statusBar (causes flickering)
    // drawStatusBar();

    tft.drawPixel(0, 0, bruceConfig.bgColor);
    if (firstRender) {
        tft.fillRoundRect(boxX, boxTopY, boxW, boxH, 5, bgcolor);
        tft.drawRoundRect(boxX, boxTopY, boxW, boxH, 5, fgcolor);
    } else if (init != last_init) {
        tft.fillRect(boxX + 2, contentTopY, boxW - 4, totalRows * rowHeightPx, bgcolor);
    }
    last_init = init;
    tft.setTextColor(fgcolor, bgcolor);
    tft.setTextSize(FM);
    tft.setCursor(boxX + BORDER_OFFSET_FROM_SCREEN_EDGE, contentTopY);

    int i = 0;
    int cont = 1;

    // check if cycling from last item to first
    if (abs(index - last_index) >= menuSize) {
        if (index > last_index) last_index = init; // from first to last
        else last_index = menuSize - 1;            // from last to first
    }

    // Scrolled-out items keep a stale tap rect otherwise; clear before repopulating the visible ones.
    for (auto &opt : options) {
        opt.w = 0;
        opt.h = 0;
    }

#if defined(HAS_TOUCH)
    if (showPageUp) {
        int16_t cursorY = tft.getCursorY();
        tft.fillRect(boxX + 2, cursorY, boxW - 4, FM * LH + 4, bgcolor);
        tft.setTextColor(getColorVariation(fgcolor), bgcolor);
        tft.drawCentreString("-- Page Up --", boxX + boxW / 2, cursorY + 4, 1);
        s_pageUpVisible = true;
        s_pageUpX = boxX;
        s_pageUpY = cursorY;
        s_pageUpW = boxW;
        s_pageUpH = FM * LH + 4;
        tft.setCursor(boxX + BORDER_OFFSET_FROM_SCREEN_EDGE, cursorY + FM * LH + 4);
        tft.setTextColor(fgcolor, bgcolor);
    }
#endif

    cont = 1;
    for (i = 0; i < options.size(); i++) {
        if (i >= init) {
            int16_t cursorY = tft.getCursorY();
            options[i].x = boxX;
            options[i].y = cursorY;
            options[i].w = boxW;
            options[i].h = FM * LH + 4;
            // Erase previously highlited element,
            if (i == last_index) {
                tft.fillRoundRect(boxX + 2, cursorY + 2, boxW - 4, FM * LH + 2, 3, bruceConfig.bgColor);
            }
            if (i == index) {
                uint16_t highlightColor = options[i].hasColor ? options[i].color : bruceConfig.priColor;
                tft.fillRoundRect(boxX + 2, cursorY + 2, boxW - 4, FM * LH + 2, 3, highlightColor);
            }

            if (options[i].selected) tft.setTextColor(selcolor, bgcolor); // if selected, change Text color
            else if (options[i].hasColor) tft.setTextColor(options[i].color, bgcolor);
            else tft.setTextColor(fgcolor, bgcolor);
            if (!options[i].enabled) tft.setTextColor(TFT_DARKGREY, bgcolor);

            String text = "";
            if (i == index) {
                text += ">";
                coord.x = boxX + BORDER_OFFSET_FROM_SCREEN_EDGE + FM * LW;
                coord.y = tft.getCursorY() + 4;
                coord.size = (boxW - 10) / (LW * FM) - 1;
                coord.fgcolor = options[i].hasColor ? options[i].color : fgcolor;
                coord.bgcolor = bgcolor;
            } else text += " ";
            text += String(options[i].label) + "                                                      ";
            tft.setCursor(boxX + BORDER_OFFSET_FROM_SCREEN_EDGE, tft.getCursorY() + 4);

            // Draw text with appropriate colors for selection
            if (i == index) {
                uint16_t highlightColor = options[i].hasColor ? options[i].color : bruceConfig.priColor;
                tft.setTextColor(bgcolor, highlightColor);
            }
            tft.println(text.substring(0, (boxW - 10) / (LW * FM) - 1));

            // Reset text color for next item
            tft.setTextColor(fgcolor, bgcolor);

            cont++;
        }
        if (cont > menuSize) break;
    }
#if defined(HAS_TOUCH)
    if (showPageDown) {
        int16_t cursorY = tft.getCursorY();
        tft.fillRect(boxX + 2, cursorY, boxW - 4, FM * LH + 4, bgcolor);
        tft.setTextColor(getColorVariation(fgcolor), bgcolor);
        tft.drawCentreString("-- Page Down --", boxX + boxW / 2, cursorY + 4, 1);
        s_pageDownVisible = true;
        s_pageDownX = boxX;
        s_pageDownY = cursorY;
        s_pageDownW = boxW;
        s_pageDownH = FM * LH + 4;
        tft.setTextColor(fgcolor, bgcolor);
    }
#endif
    int rowsDrawnThisPage = menuSize + (showPageUp ? 1 : 0) + (showPageDown ? 1 : 0);
    for (int r = rowsDrawnThisPage; r < totalRows; r++) {
        int16_t cursorY = tft.getCursorY();
        tft.fillRect(boxX + 2, cursorY, boxW - 4, rowHeightPx, bgcolor);
        tft.setCursor(boxX + BORDER_OFFSET_FROM_SCREEN_EDGE, cursorY + rowHeightPx);
    }
    // update history
    last_index = index;
#if defined(HAS_TOUCH)
    drawCloseButton();
    TouchFooter();
#endif
    return coord;
}

/***************************************************************************************
** Function name: drawSubmenu
** Description:   draw a modern styled submenu list.
***************************************************************************************/
void drawSubmenu(int index, std::vector<Option> &options, const char *title, bool partial) {
#ifdef ULTRA_ROUNDED_UI
    ultraDrawSubmenu(index, options, title, partial);
#else
    // partial = true: only repaint the selected item (used to animate the marquee without flicker).
#if defined(HAS_TOUCH)
    // The close button covers the battery. Redrawing the battery on every refresh would paint over it,
    // so it is only drawn with the first draw of a menu (before the close button goes on top).
    if (!partial) drawStatusBar(!s_submenuChromeDrawn);
#else
    if (!partial) drawStatusBar();
#endif

    const int menuSize = static_cast<int>(options.size());
    if (menuSize <= 0) return;
    if (index < 0 || index >= menuSize) index = 0;

    // Restart marquee timing when the selection changes.
    if (index != s_submenuMarqueeIndex) {
        s_submenuMarqueeIndex = index;
        s_submenuMarqueeStartMs = millis();
    }
    s_submenuMarqueeActive = false;

    // Vertical submenu list: left aligned, bordered items, gradient-like
    // backgrounds and a strong visual state for the currently selected item.
    // The gradient is rendered as several horizontal bands for compatibility
    // with TFT displays that do not provide a generic gradient primitive.
    // Spacing scales with the screen: unit is ~2 px on 128 px screens, 4 on 160, 6 on 240+. Every padding
    // below is a multiple of it so tiny, small and big screens keep the same proportions.
    const int unit = max(2, min(tftWidth, tftHeight) / 40);
    // Without a border (theme.border off, or HIDE_BORDER) the menu runs to the screen edge offset, lined up
    // with the touch footer buttons
    const bool hasBorder = BORDER_ENABLED;
    const int menuRowInset = hasBorder ? max(2, unit * 3 / 4) : 0; // gap between the border and the menu rows
    const int outerX = hasBorder ? BORDER_OFFSET_FROM_SCREEN_EDGE + 2 : BORDER_OFFSET_FROM_SCREEN_EDGE;
    const int outerW = tftWidth - 2 * outerX;
    const int itemMargin = outerX + menuRowInset; // distance from screen edge to menu item row (left/right)
    // Heading band: tighter on small screens (<= 170 px tall), and none at all when there is no title
    const bool hasTitle = title && title[0];
    const int titleY = STATUS_BAR_HEIGHT - max(0, 6 - unit);
    const int titleGap = max(1, unit - 1);
    int contentTop = titleY + max(2, unit / 2 + 1); // no title: just clear the status bar
    if (hasTitle) contentTop = titleY + LH * FP + titleGap;
#if defined(HAS_TOUCH)
    const int noBorderBottom = tftHeight - 5; // keep a gap above the footer buttons
#else
    const int noBorderBottom = tftHeight - BORDER_OFFSET_FROM_SCREEN_EDGE;
    const int contentBottom =
        hasBorder ? tftHeight - BORDER_OFFSET_BOTTOM - (itemMargin - BORDER_OFFSET_FROM_SCREEN_EDGE) : noBorderBottom;
#endif
    const int contentH = contentBottom - contentTop;

    // Always show at least 3 items
    // Preferred sizing first, if fewer than 3 fit, shrink gap, then row height, then text size.
#if !defined(HAS_TOUCH)
    const int minVisible = min(3, menuSize);
#endif
    const int textH = FM * LH;

    int itemGap = max(2, unit - 1);
#if defined(HAS_TOUCH)
    int itemH = (textH + 14) * 5 / 4; // touch - rows are 25% taller so they are easier to hit with a finger
#else
    int itemH = textH + 2 * unit + 2; // vertical padding per row scales with the screen
#endif
    int visibleItems = contentH / (itemH + itemGap);

#if defined(HAS_TOUCH)
    // Touch - rows never shrink below the finger-friendly height. If fewer than 3 fit, show fewer and scroll.
    visibleItems = (contentH + itemGap) / (itemH + itemGap); // n rows need n*itemH + (n-1)*gap
    if (visibleItems < 1) visibleItems = 1;
#else
    if (visibleItems < minVisible) {
        visibleItems = minVisible;
        itemGap = 3;
        itemH = (contentH - (visibleItems - 1) * itemGap) / visibleItems;
        if (itemH < textH + 4) { // still too tight: minimum gap
            itemGap = 1;
            itemH = (contentH - (visibleItems - 1) * itemGap) / visibleItems;
        }
    }
#endif
    // Final pass: gap stays fixed, rows grow so the list fills contentH exactly.
    itemH = (contentH + itemGap) / visibleItems - itemGap;

#if defined(HAS_TOUCH)
    // On Touch devices when the list overflows need to reserve space on the right for scroll arrows.
    const int arrowW = menuSize > visibleItems ? 34 : 0;
#else
    const int arrowW = 0;
#endif
    // A list that overflows gets a scrollbar at the far right: just inside the border, or at the screen edge
    // when there is no border. The rows give up only as much width as it needs, plus a 2 px gap.
    const bool hasScroll = menuSize > visibleItems;
    const int scrollW = 4;
    const int scrollX = outerX + outerW - scrollW;
    const int scrollSpace = hasScroll ? max(0, outerX + outerW - menuRowInset - (scrollX - 2)) : 0;
    const int itemTextSize = itemH >= textH + 2 ? FM : FP;

    // Keep the selected item visible while scrolling through long submenus. The view only moves when the
    // selection leaves it (it stays put otherwise); when the menu first opens the selection is centred.
    const int maxFirstRow = max(0, menuSize - visibleItems);
    int first = s_submenuViewFirst;
    if (first < 0) first = index - visibleItems / 2;
    else if (index < first) first = index;
    else if (index >= first + visibleItems) first = index - visibleItems + 1;
    if (first > maxFirstRow) first = maxFirstRow;
    if (first < 0) first = 0;

#if defined(HAS_TOUCH)
    // Touch scrolling moves whole rows (the selection stays where it is); -1 = automatic.
    if (s_subScrollRow >= 0) first = min(s_subScrollRow, maxFirstRow);

    // Publish the row layout for touch hit-testing in loopOptions().
    s_subRows = min(visibleItems, SUBMENU_MAX_ROWS);
    s_subFirst = first;
    s_subCardX = outerX + menuRowInset;
    s_subCardW = outerW - 2 * menuRowInset - arrowW - scrollSpace;
    s_subPitch = max(1, (contentH + itemGap) / visibleItems);
    s_subUpRow = max(0, first - visibleItems);
    s_subDownRow = min(maxFirstRow, first + visibleItems);
    for (int r = 0; r < s_subRows; r++) s_subRowY[r] = contentTop + (r * (contentH + itemGap)) / visibleItems;
#endif
    s_submenuViewFirst = first; // the next draw keeps this view unless the selection leaves it

    if (!partial) {
        tft.fillRect(outerX, contentTop, outerW, contentH, bruceConfig.bgColor);

        // Title.
        tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
        tft.setTextSize(FP);
        tft.setTextDatum(TL_DATUM);
        tft.drawString(title, BORDER_PAD_X, titleY);
    }

    const uint16_t primary = bruceConfig.priColor;
    const uint16_t secondary = bruceConfig.secColor;
    const uint16_t background = bruceConfig.bgColor;

    for (int row = 0; row < visibleItems; row++) {
        const int idx = first + row;
        if (idx >= menuSize) break;

#if defined(HAS_TOUCH)
        const bool selected = idx == index && !s_subHideSelection;
#else
        const bool selected = idx == index;
#endif
        if (partial && !selected) continue;
        const bool enabled = options[idx].enabled;
        const int x = outerX + menuRowInset;
        const int y = contentTop + (row * (contentH + itemGap)) / visibleItems;
        const int yNext = contentTop + ((row + 1) * (contentH + itemGap)) / visibleItems;
        const int h = yNext - y - itemGap;
        const int w = outerW - 2 * menuRowInset - arrowW - scrollSpace;

        const uint16_t gradientStart =
            enabled ? selected ? blendColors(background, primary, 150) : blendColors(background, primary, 15)
                    : blendColors(background, TFT_DARKGREY, 30);
        const uint16_t gradientEnd =
            enabled ? selected ? blendColors(background, primary, 250) : blendColors(background, primary, 60)
                    : blendColors(background, TFT_DARKGREY, 80);

        // Two different things are shown on a row
        //  - The cursor ("selected" here): the item the user is moving with up/down/scroll: brighter
        //  gradient, secondary-colour border, dark text;
        //  - A marked option (Option::selected): the current setting(s), possibly several: a tick on the
        //  right and secondary-colour text. Option::color, when set, tints the border and text of the item.
        const bool marked = options[idx].selected;
        const uint16_t accent = options[idx].hasColor ? options[idx].color : primary;
        uint16_t borderColor;
        if (!enabled) borderColor = TFT_DARKGREY;
        else if (selected) borderColor = secondary;
        else borderColor = accent;

        drawGradientButton(x, y, w, h, gradientStart, gradientEnd, borderColor, 5);
#if defined(E_PAPER_DISPLAY)
        // No filled highlight there: the selection is shown by a thicker border (pri/sec are usually
        // the same colour).
        if (selected) {
            tft.drawRoundRect(x + 1, y + 1, w - 2, h - 2, 4, borderColor);
            tft.drawRoundRect(x + 2, y + 2, w - 4, h - 4, 3, borderColor);
        }
#endif

        tft.setTextSize(itemTextSize);
        String text = options[idx].label;

        // Long labels: the selected item scrolls (marquee), the others are truncated with "..".
        const int textPad = 2 * unit; // inner left padding of a row
        const int textPadR = textPad; // inner right padding matches the left (it is also where the tick sits)
        const int textX = x + textPad;
        const int tickW = 16 * min(h, 40) / 34; // tick width, scaled with the row height
        const int textPadRight =
            marked ? textPadR + tickW + 6 : textPadR; // marked items keep room for the tick
        const int charW =
            6 *
            itemTextSize; // glyph width of the font drawString() uses below (font 1 = 6 px); LW can differ
        const int maxChars = max(1, (w - (textX - x) - textPadRight) / charW);
        const int textLen = static_cast<int>(text.length());
#if defined(E_PAPER_DISPLAY)
        const bool marquee = false; // every step would cost a panel refresh
#else
        const bool marquee = selected;
#endif
        if (textLen > maxChars) {
            if (marquee) {
                const int overflow = textLen - maxChars;
                const uint32_t stepMs = 300;   // time per character shift
                const uint32_t pauseMs = 1200; // hold at start and at end
                const uint32_t period = 2 * pauseMs + overflow * stepMs;
                // Time within the current scroll cycle, from when item was selected.
                const uint32_t t = (millis() - s_submenuMarqueeStartMs) % period;
                const int offset =
                    t < pauseMs ? 0 : (t < pauseMs + overflow * stepMs ? (t - pauseMs) / stepMs : overflow);
                text = text.substring(offset, offset + maxChars);

                // Schedule the next redraw.
                const uint32_t nextT = offset >= overflow ? period : pauseMs + (offset + 1) * stepMs;
                s_submenuMarqueeActive = true;
                s_submenuMarqueeNextMs = millis() - t + nextT;
            } else if (maxChars > 2) {
                text = text.substring(0, maxChars - 2) + "..";
            } else {
                text = text.substring(0, maxChars);
            }
        }

#if defined(E_PAPER_DISPLAY)
        // no filled highlight there, so the selected text cannot be drawn in the background colour
        uint16_t textColor = !enabled ? TFT_DARKGREY : (selected ? accent : (marked ? secondary : accent));
#else
        uint16_t textColor =
            !enabled ? TFT_DARKGREY : (selected ? background : (marked ? secondary : accent));
#endif
        tft.setTextColor(textColor);
        tft.setTextDatum(ML_DATUM);
        tft.drawString(text, textX, y + h / 2 + itemTextSize / 2, SMOOTH_FONT);
        tft.setTextDatum(TL_DATUM);

        if (marked) { // Tick at the right end of the row, scaled to the row height (designed for 34 px rows)
            const int sc = min(h, 40);
            const int tx =
                x + w - textPadR * 3 / 4 - 8 * sc / 34; // right end of the tick sits inside the padding
            const int ty = y + h / 2;
            const int x0 = tx - 6 * sc / 34, y0 = ty;
            const int x1 = tx - 2 * sc / 34, y1 = ty + 5 * sc / 34;
            const int x2 = tx + 8 * sc / 34, y2 = ty - 6 * sc / 34;
            const int thick = h >= 30 ? 1 : 0; // 3 px strokes on tall rows, 2 px on short ones
            for (int o = (thick ? -1 : 0); o <= 1; o++) {
                tft.drawLine(x0, y0 + o, x1, y1 + o, textColor);
                tft.drawLine(x1, y1 + o, x2, y2 + o, textColor);
            }
        }
    }

    if (partial) return; // marquee tick - nothing changed

    // Thin scrollbar on the right shows the current position in the submenu.
    // It travels only between the top and bottom of the menu rows (contentTop .. contentTop + contentH).
    // Height shows how much of the list is on screen, never less than a quarter of the track so it stays
    // easy to see on small screens.
    const int indicatorH = min(contentH, max(contentH / 4, contentH * visibleItems / menuSize));
    const int indicatorTravel = contentH - indicatorH;
#if defined(HAS_TOUCH)
    // While scrolled by touch track the first visible row (the selection may be off screen).
    const int indicatorY =
        contentTop + (s_subScrollRow >= 0 ? (first * indicatorTravel) / max(1, maxFirstRow)
                                          : (index * indicatorTravel) / max(1, menuSize - 1));
#else
    const int indicatorY = contentTop + (index * indicatorTravel) / max(1, menuSize - 1);
#endif
    if (hasScroll) { tft.fillRoundRect(scrollX, indicatorY, scrollW, indicatorH, 2, primary); }

#if defined(HAS_TOUCH)
    // Page up/down buttons fill the reserved right space, half of the vertical height each.
    // A button that cannot be used is drawn faded and ignores touch.
    s_pageUpVisible = false;
    s_pageDownVisible = false;
    if (arrowW > 0) {
        const int colX = outerX + outerW - menuRowInset - scrollSpace - arrowW;
        const int halfH = contentH / 2;

        s_pageUpVisible = first > 0; // top half
        s_pageUpX = colX;
        s_pageUpY = contentTop;
        s_pageUpW = arrowW;
        s_pageUpH = halfH;
        drawPageButton(colX + 2, contentTop, arrowW - 2, halfH - 2, true, s_pageUpVisible);

        s_pageDownVisible = first < maxFirstRow; // bottom half
        s_pageDownX = colX;
        s_pageDownY = contentTop + halfH;
        s_pageDownW = arrowW;
        s_pageDownH = contentH - halfH;
        drawPageButton(colX + 2, contentTop + halfH, arrowW - 2, contentH - halfH, false, s_pageDownVisible);
    }

    // Close button and footer never change so they are drawn once per menu.
    if (!s_submenuChromeDrawn) {
        drawCloseButton();
        TouchFooter();
        s_submenuChromeDrawn = true;
    }
#endif
#endif
}

#ifdef ULTRA_ROUNDED_UI
// M1: the Bruce tools draw with priColor. Dark blue on black was unreadable: it follows the accent of the
// design while it is unreadable or still a design accent; any other readable colour the user picked stays.
void ultraToolColor() {
    static uint16_t applied = 0;
    auto lum = [](uint16_t c) {
        return .2126f * powf((c >> 11) / 31.f, 2.2f) + .7152f * powf((c >> 5 & 63) / 63.f, 2.2f) + .0722f * powf((c & 31) / 31.f, 2.2f);
    };
    const uint16_t accent = SparkUI::menu().accent, pri = bruceConfig.priColor;
    const float a = lum(pri), b = lum(bruceConfig.bgColor);
    bool follows = pri == applied || pri == accent || (max(a, b) + .05f) / (min(a, b) + .05f) < 4.5f;
    for (const auto &t : SparkUI::themes) follows = follows || pri == t.accent;
    if (!follows) return;
    bruceConfig.priColor = applied = accent;
}
#endif
void drawStatusBar(bool showBattery) {
#if defined(HIDE_STATUS_BAR)
    // Status bar hidden at build time: keep the border, skip battery, separator, clock and icons.
    if (BORDER_ENABLED) {
        tft.drawRoundRect(
            BORDER_OFFSET_FROM_SCREEN_EDGE,
            BORDER_OFFSET_FROM_SCREEN_EDGE,
            tftWidth - 2 * BORDER_OFFSET_FROM_SCREEN_EDGE,
            tftHeight - BORDER_OFFSET_FROM_SCREEN_EDGE - BORDER_OFFSET_BOTTOM,
            5,
            bruceConfig.priColor
        );
    }
    return;
#endif
#ifdef ULTRA_ROUNDED_UI
    const int left = UltraUI::statusInset;
    const int right = tftWidth - left;
    const int textY = 16;
    tft.fillRect(left, 9, right - left - (showBattery ? 0 : CLOSE_BTN_W), 22, bruceConfig.bgColor);
    setTftDisplay(left, textY, SparkUI::menu().secondary, FP, bruceConfig.bgColor);
    // M1: same font as the menu header; the screen logger (/getscreen) keeps the plain text calls
    const bool smooth = tft.native() && !tft.getLogging();
    auto stat = [&](const String &s, int x, bool rightAligned, uint16_t ink) {
        const auto &f = UltraType::font(UltraFaceData::MF_STAT);
        UltraMenu::plot() = ultraPlotPx;
        UltraMenu::text(f, s.c_str(), rightAligned ? x - UltraMenu::width(f, s.c_str(), -2) : x, UltraMenu::baseFor(f, 20), -2, ink, bruceConfig.bgColor);
    };
    if (clock_set) {
        updateTimeStr(ultraLocal(_rtc.getTimeStruct()));
        const String now = String(timeStr).substring(0, 5);
        if (smooth) stat(now, left, false, SparkUI::menu().secondary); else tft.print(now);
    } else if (smooth) stat("Liri Spark", left, false, SparkUI::menu().secondary);
    else tft.print("LIRI SPARK");
    if (showBattery) {
        const int bat = getBattery();
        if (bat > 0) {
            if (bat < 16) tft.setTextColor(TFT_RED, bruceConfig.bgColor);
            const String level = isCharging() ? String("CHG") : String(bat) + "%";
            if (smooth) stat(level, right, true, bat < 16 ? TFT_RED : SparkUI::menu().secondary);
            else tft.drawRightString(level, right, textY, 1);
            tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
        }
    }
#else
    if (showBattery) {
        uint8_t bat = getBattery();
        if (bat > 0) drawBatteryStatus(bat);
    }

    if (bruceConfig.theme.border) {
        tft.drawRoundRect(
            BORDER_OFFSET_FROM_SCREEN_EDGE,
            BORDER_OFFSET_FROM_SCREEN_EDGE,
            tftWidth - 2 * BORDER_OFFSET_FROM_SCREEN_EDGE,
            tftHeight - BORDER_OFFSET_FROM_SCREEN_EDGE - BORDER_OFFSET_BOTTOM,
            5,
            bruceConfig.priColor
        );
        tft.drawLine(
            BORDER_OFFSET_FROM_SCREEN_EDGE,
            STATUS_BAR_HEIGHT - 5,
            tftWidth - BORDER_OFFSET_FROM_SCREEN_EDGE - 1,
            STATUS_BAR_HEIGHT - 5,
            bruceConfig.priColor
        );
    }

    if (clock_set) {
        setTftDisplay(BORDER_PAD_X, STATUS_TEXT_Y, bruceConfig.priColor, FP, bruceConfig.bgColor);
        tft.fillRect(BORDER_PAD_X, STATUS_TEXT_Y, LW * FP * 10, LH * FP, bruceConfig.bgColor);
#if defined(HAS_RTC)
        updateTimeStr(_rtc.getTimeStruct());
#else
        updateTimeStr(rtc.getTimeStruct());
#endif
        tft.print(timeStr);
    } else {
        setTftDisplay(BORDER_PAD_X, STATUS_TEXT_Y, bruceConfig.priColor, FP, bruceConfig.bgColor);
        tft.print("BRUCE " + String(BRUCE_VERSION));
    }

#endif
    int iconCount = 0;
    bool showSD = sdcardMounted;
    bool showGPS = gpsConnected;
#ifdef CONFIG_IDF_TARGET_ESP32P4
    bool showWifi = WiFi.isConnected() || WiFi.AP.started();
#else
    bool showWifi = (WiFi.getMode() != 0);
#endif
    bool showWeb = isWebUIActive;
    bool showBLE = BLEConnected;
    bool showWG = isConnectedWireguard;
    if (showSD) iconCount++;
    if (showGPS) iconCount++;
    if (showWifi) iconCount++;
    if (showWeb) iconCount++;
    if (showBLE) iconCount++;
    if (showWG) iconCount++;

    if (iconCount > 0) {
        // Icon glyphs are fixed-size bitmaps (not text), so they don't scale with FP/FM/FG;
        // only their position within the status bar is kept relative.
        const int IW = 16;
        const int IH = 16;
#ifdef ULTRA_ROUNDED_UI
        const int GAP = 3;
        int totalW = iconCount * IW + (iconCount - 1) * GAP;
        int sx = (tftWidth + 12 - totalW) / 2;
        int iy = 12;
#else
        const int GAP = 6;
        int totalW = iconCount * IW + (iconCount - 1) * GAP;
        int sx = (tftWidth - totalW) / 2;
        int iy = BORDER_OFFSET_FROM_SCREEN_EDGE + 2;
#endif
        int idx = 0;

        if (showSD) {
            int x = sx + idx * (IW + GAP);
            tft.fillRect(x, iy, IW, IH, bruceConfig.bgColor);
            drawSdSmall(x, iy);
            idx++;
        }
        if (showGPS) {
            int x = sx + idx * (IW + GAP);
            tft.fillRect(x, iy, IW, IH, bruceConfig.bgColor);
            drawGpsSmall(x, iy);
            idx++;
        }
        if (showWifi) {
            int x = sx + idx * (IW + GAP);
            tft.fillRect(x, iy, IW, IH, bruceConfig.bgColor);
            drawWifiSmall(x, iy);
            idx++;
        }
        if (showWeb) {
            int x = sx + idx * (IW + GAP);
            tft.fillRect(x, iy, IW, IH, bruceConfig.bgColor);
            drawWebUISmall(x, iy);
            idx++;
        }
        if (showBLE) {
            int x = sx + idx * (IW + GAP);
            tft.fillRect(x, iy, IW, IH, bruceConfig.bgColor);
            drawBLESmall(x, iy);
            idx++;
        }
        if (showWG) {
            int x = sx + idx * (IW + GAP);
            tft.fillRect(x, iy, IW, IH, bruceConfig.bgColor);
            drawWireguardStatus(x, iy);
            idx++;
        }
    }
}

void drawMainBorder(bool clear) {
#ifdef ULTRA_ROUNDED_UI
    ultraToolColor();
#endif
    if (clear) {
#ifdef ULTRA_ROUNDED_UI
        canvasHoldFlush(400); // 22.12.2026 user: kein Zwischenbild, altes Bild bleibt bis der neue Bildschirm steht
#endif
        tft.drawPixel(0, 0, 0);
        tft.fillScreen(bruceConfig.bgColor);
    }
    setTftDisplay(BORDER_PAD_X, BORDER_PAD_X, bruceConfig.priColor, FP, bruceConfig.bgColor);
    tft.setTextDatum(0);

    // if(wifiConnected) {tft.print(timeStr);} else {tft.print("BRUCE 1.0b");}

    drawStatusBar();

#if defined(HAS_TOUCH)
    TouchFooter();
#ifdef ULTRA_ROUNDED_UI
    setTftDisplay(36,68,TFT_WHITE,FP,bruceConfig.bgColor);
#endif
#endif
}

void drawMainBorderWithTitle(const String &title, bool clear) {
    drawMainBorder(clear);
    printTitle(title);
}

void printTitle(const String &title) {
#ifdef ULTRA_ROUNDED_UI
    GuitionCanvasGuard frame;
    tft.fillRect(48,34,tftWidth-96,29,bruceConfig.bgColor);
    ultraText(UltraGerman::say(title.c_str()),tftWidth/2,48,tftWidth-116,SparkUI::menu().accent,bruceConfig.bgColor);
    setTftDisplay(36,68,TFT_WHITE,FP,bruceConfig.bgColor);
    return;
#endif
    String t = title;
    t.toUpperCase();
    tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);

    // Scale down title font if it doesn't fit the screen width
    int titleSize = FM;
    while (titleSize > FP && (int)(t.length() * titleSize * LW) > tftWidth - 2 * BORDER_PAD_X) {
        titleSize--;
    }

    tft.setTextSize(titleSize);
    tft.setCursor((tftWidth - (t.length() * titleSize * LW)) / 2, BORDER_PAD_Y);
    tft.println(t);

    tft.setTextSize(FP);
}

void printSubtitle(const String &subtitle, bool withLine) {
#ifdef ULTRA_ROUNDED_UI
    ultraText(UltraGerman::say(subtitle.c_str()),tftWidth/2,80,tftWidth-84,TFT_WHITE,bruceConfig.bgColor);
    if(withLine) tft.drawFastHLine(44,96,tftWidth-88,SparkUI::menu().active);
    setTftDisplay(36,withLine?103:95,TFT_WHITE,FP,bruceConfig.bgColor);
    return;
#endif
    int16_t cursorX = (tftWidth - (subtitle.length() * FP * LW)) / 2;
    tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
    tft.setTextSize(FP);

    tft.setCursor(cursorX, BORDER_PAD_Y + FM * LH);
    tft.println(subtitle);

    if (withLine) {
        String line = "";
        for (byte i = 0; i < subtitle.length(); i++) line += "-";

        tft.setCursor(cursorX, tft.getCursorY());
        tft.println(line);
    }
}

void printFootnote(const String &text) {
#ifdef ULTRA_ROUNDED_UI
    tft.fillRoundRect(52,tftHeight-44,tftWidth-104,32,14,SparkUI::menu().surface);
    ultraText(text,tftWidth/2,tftHeight-28,tftWidth-124,TFT_WHITE,SparkUI::menu().surface);
    return;
#endif
    tft.setTextSize(FP);
    tft.drawRightString(text, tftWidth - BORDER_PAD_X, tftHeight - BORDER_PAD_X - FP * LH, SMOOTH_FONT);
}

void printCenterFootnote(const String &text) {
#ifdef ULTRA_ROUNDED_UI
    tft.fillRoundRect(52,tftHeight-44,tftWidth-104,32,14,SparkUI::menu().surface);
    ultraText(text,tftWidth/2,tftHeight-28,tftWidth-124,TFT_WHITE,SparkUI::menu().surface);
    return;
#endif
    tft.fillRect(
        BORDER_PAD_X,
        tftHeight - BORDER_PAD_X - FP * LH,
        tftWidth - 2 * BORDER_PAD_X,
        FP * LH,
        bruceConfig.bgColor
    );
    tft.setTextSize(FP);
    tft.drawCentreString(text, tftWidth / 2, tftHeight - BORDER_PAD_X - FP * LH, SMOOTH_FONT);
}

void drawBatteryStatus(uint8_t bat) {
    if (bat == 0) return;

    bool charging = isCharging();

    uint16_t color = bruceConfig.priColor;
    uint16_t barcolor = bruceConfig.priColor;
    if (bat < 16) barcolor = color = TFT_RED;

    const int battH = STATUS_BAR_HEIGHT - (5 + BORDER_OFFSET_FROM_SCREEN_EDGE + FP * 2);
    const int battW = 2 * battH;
    const int battY = BORDER_OFFSET_FROM_SCREEN_EDGE + FP;
    const int battX = tftWidth - BORDER_OFFSET_FROM_SCREEN_EDGE - battW - FP;
    const int insetX = FP;
    const int insetY = FP;
    const int barW = battW - 2 * insetX;
    const int barH = battH - 2 * insetY;
    const int textGap = FP + 3;
    const int textClearW = 4 * LW * FP + 4; // fits "100%" / "CHG"

    tft.fillRect(battX - textGap - textClearW, battY, textClearW, battH + 1, bruceConfig.bgColor);
    int textY = STATUS_TEXT_Y; // top-align with the clock/version text drawn at STATUS_TEXT_Y

    tft.setTextSize(FP);
    if (charging) {
        tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
        tft.drawRightString("CHG", battX - textGap, textY, 1);
    } else {
        tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
        tft.drawRightString((bat == 100 ? "" : " ") + String(bat) + "%", battX - textGap, textY, 1);
    }

    tft.drawRoundRect(battX, battY, battW, battH, 2, color);
    tft.fillRoundRect(battX + insetX, battY + insetY, barW * bat / 100, barH, 1, barcolor);
    tft.drawLine(
        battX + insetX + barW / 3,
        battY + insetY,
        battX + insetX + barW / 3,
        battY + insetY + barH,
        bruceConfig.bgColor
    );
    tft.drawLine(
        battX + insetX + 2 * barW / 3,
        battY + insetY,
        battX + insetX + 2 * barW / 3,
        battY + insetY + barH,
        bruceConfig.bgColor
    );
}

void drawWireguardStatus(int x, int y) {
    tft.fillRect(x, y, 16, 16, bruceConfig.bgColor);
    if (isConnectedWireguard) {
        tft.drawRoundRect(x + 4, y + 2, 8, 8, 3, bruceConfig.priColor);
        tft.fillRoundRect(x + 3, y + 7, 10, 7, 1, bruceConfig.priColor);
    } else {
        tft.drawRoundRect(x + 4, y + 2, 8, 8, 3, bruceConfig.priColor);
        tft.drawRoundRect(x + 3, y + 7, 10, 7, 1, bruceConfig.priColor);
    }
}

// desenhos do menu principal, sprite "draw" com 80x80 pixels

void drawSdSmall(int x, int y) {
    tft.fillRect(x, y, 16, 16, bruceConfig.bgColor);
    tft.drawLine(x + 3, y + 2, x + 3, y + 14, bruceConfig.priColor);
    tft.drawLine(x + 3, y + 14, x + 13, y + 14, bruceConfig.priColor);
    tft.drawLine(x + 13, y + 14, x + 13, y + 5, bruceConfig.priColor);
    tft.drawLine(x + 13, y + 5, x + 10, y + 2, bruceConfig.priColor);
    tft.drawLine(x + 10, y + 2, x + 3, y + 2, bruceConfig.priColor);

    tft.drawLine(x + 5, y + 4, x + 5, y + 6, bruceConfig.priColor);
    tft.drawLine(x + 7, y + 4, x + 7, y + 6, bruceConfig.priColor);
    tft.drawLine(x + 9, y + 4, x + 9, y + 6, bruceConfig.priColor);
    tft.drawLine(x + 11, y + 5, x + 11, y + 6, bruceConfig.priColor);
}

void drawWifiSmall(int x, int y) {
    tft.fillRect(x, y, 16, 16, bruceConfig.bgColor);
    tft.fillCircle(x + 8, y + 13, 1, bruceConfig.priColor);
    tft.drawArc(x + 8, y + 13, 4, 6, 135, 225, bruceConfig.priColor, bruceConfig.bgColor);
    tft.drawArc(x + 8, y + 13, 9, 11, 135, 225, bruceConfig.priColor, bruceConfig.bgColor);
}

void drawWebUISmall(int x, int y) {
    tft.fillRect(x, y, 16, 16, bruceConfig.bgColor);
    tft.drawCircle(x + 8, y + 8, 6, bruceConfig.priColor);
    tft.drawLine(x + 3, y + 4, x + 13, y + 4, bruceConfig.priColor);
    tft.drawLine(x + 2, y + 8, x + 14, y + 8, bruceConfig.priColor);
    tft.drawLine(x + 3, y + 12, x + 13, y + 12, bruceConfig.priColor);
}

void drawBLESmall(int x, int y) {
    tft.fillRect(x, y, 16, 16, bruceConfig.bgColor);
    tft.drawWideLine(x + 8, y + 8, x + 4, y + 4, 2, bruceConfig.priColor, bruceConfig.bgColor);
    tft.drawWideLine(x + 8, y + 8, x + 4, y + 12, 2, bruceConfig.priColor, bruceConfig.bgColor);
    tft.drawTriangle(x + 8, y + 8, x + 8, y + 2, x + 12, y + 5, bruceConfig.priColor);
    tft.drawTriangle(x + 8, y + 8, x + 8, y + 14, x + 12, y + 11, bruceConfig.priColor);
}

void drawBLE_beacon(int x, int y, uint16_t color) {
    tft.fillRect(x, y, 40, 80, bruceConfig.bgColor);
    tft.drawWideLine(40 + x, 53 + y, 2 + x, 26 + y, 5, color, bruceConfig.bgColor);
    tft.drawWideLine(40 + x, 26 + y, 2 + x, 53 + y, 5, color, bruceConfig.bgColor);
    tft.drawWideLine(40 + x, 53 + y, 20 + x, 68 + y, 5, color, bruceConfig.bgColor);
    tft.drawWideLine(40 + x, 26 + y, 20 + x, 12 + y, 5, color, bruceConfig.bgColor);
    tft.drawWideLine(20 + x, 12 + y, 20 + x, 68 + y, 5, color, bruceConfig.bgColor);
    tft.fillTriangle(40 + x, 26 + y, 20 + x, 40 + y, 20 + x, 12 + y, color);
    tft.fillTriangle(40 + x, 53 + y, 20 + x, 40 + y, 20 + x, 68 + y, color);
}

void drawGPS(int x, int y) {
    tft.fillRect(x, y, 80, 80, bruceConfig.bgColor);
    tft.drawEllipse(40 + x, 70 + y, 15, 8, bruceConfig.priColor);
    tft.drawArc(40 + x, 25 + y, 23, 7, 0, 340, bruceConfig.priColor, bruceConfig.bgColor);
    tft.fillTriangle(40 + x, 70 + y, 20 + x, 64 + y, 60 + x, 64 + y, bruceConfig.priColor);
}

void drawGpsSmall(int x, int y) {
    tft.fillRect(x, y, 16, 16, bruceConfig.bgColor);
    tft.drawEllipse(x + 8, y + 13, 4, 3, bruceConfig.priColor);
    tft.drawArc(x + 8, y + 5, 5, 2, 0, 360, bruceConfig.priColor, bruceConfig.bgColor);
    tft.fillTriangle(x + 8, y + 14, x + 4, y + 8, x + 12, y + 8, bruceConfig.priColor);
}

void drawCreditCard(int x, int y) {
    tft.fillRect(x, y, 70, 50, bruceConfig.bgColor);
    tft.fillRoundRect(x + 5, y + 5, 60, 40, 5, bruceConfig.priColor);
    tft.fillRect(x + 5, y + 15, 60, 10, getColorVariation(bruceConfig.priColor, 3, -1));
    tft.fillRect(x + 10, y + 30, 12, 10, getColorVariation(bruceConfig.priColor, 3, 1));
    tft.drawRect(x + 10, y + 30, 12, 10, getColorVariation(bruceConfig.priColor, 5, -1));
    tft.drawRect(x + 10 + 4, y + 30, 4, 10, getColorVariation(bruceConfig.priColor, 5, -1));
    tft.drawRect(x + 10, y + 33, 5, 4, getColorVariation(bruceConfig.priColor, 5, -1));
    tft.drawRect(x + 17, y + 33, 5, 4, getColorVariation(bruceConfig.priColor, 5, -1));
    tft.fillRect(x + 30, y + 35, 30, 5, getColorVariation(bruceConfig.priColor, 5, 1));
}

void drawMfkey32Icon(int x, int y) {
    tft.drawRect(x + 2, y + 15, 24, 40, bruceConfig.priColor);
    tft.drawRect(x + 5, y + 18, 18, 12, bruceConfig.priColor);
    tft.drawRect(x + 5, y + 34, 18, 18, bruceConfig.priColor);
    tft.drawLine(x + 5, y + 40, x + 22, y + 40, bruceConfig.priColor);
    tft.drawLine(x + 5, y + 46, x + 22, y + 46, bruceConfig.priColor);
    tft.drawLine(x + 11, y + 34, x + 11, y + 51, bruceConfig.priColor);
    tft.drawLine(x + 17, y + 34, x + 17, y + 51, bruceConfig.priColor);
    tft.drawRect(x + 30, y + 10, 25, 35, bruceConfig.priColor);
    int startX = x + 32;
    int startY = y + 12;
    int endX = x + 52;
    int endY = y + 32;
    int step = 2;
    int turns = 0;

    while (startX <= endX && startY <= endY && turns < 3) {
        for (int i = startX; i <= endX; i++) { tft.drawPixel(i, startY, bruceConfig.priColor); }
        startY += step;
        for (int i = startY; i <= endY; i++) { tft.drawPixel(endX, i, bruceConfig.priColor); }
        endX -= step;
        for (int i = endX; i >= startX; i--) { tft.drawPixel(i, endY, bruceConfig.priColor); }
        endY -= step;
        for (int i = endY; i >= startY; i--) { tft.drawPixel(startX, i, bruceConfig.priColor); }
        startX += step;
        turns++;
    }
    tft.fillRect(x + 40, y + 36, 6, 6, getColorVariation(bruceConfig.priColor, 3, 1));
}

void drawMfkey64Icon(int x, int y) {
    drawMfkey32Icon(x, y);
    tft.fillRoundRect(x + 40, y + 6, 24, 14, 4, bruceConfig.bgColor);
    tft.drawRoundRect(x + 40, y + 6, 24, 14, 4, getColorVariation(bruceConfig.priColor, 3, -1));
    tft.drawCircle(x + 48, y + 12, 4, getColorVariation(bruceConfig.priColor, 3, -1));
}

// ####################################################################################################
//  Draw a JPEG on the TFT, images will be cropped on the right/bottom sides if they do not fit
// ####################################################################################################
//  from:
//  https://github.com/Bodmer/TFT_eSPI/blob/master/examples/Generic/ESP32_SDcard_jpeg/ESP32_SDcard_jpeg.ino
//  This function assumes xpos,ypos is a valid screen coordinate. For convenience images that do not
//  fit totally on the screen are cropped to the nearest MCU size and may leave right/bottom borders.
void jpegRender(int xpos, int ypos) {

    // jpegInfo(); // Print information from the JPEG file (could comment this line out)

    uint16_t *pImg;
    uint16_t mcu_w = JpegDec.MCUWidth;
    uint16_t mcu_h = JpegDec.MCUHeight;
    uint32_t max_x = JpegDec.width;
    uint32_t max_y = JpegDec.height;

    bool swapBytes = tft.getSwapBytes();
    tft.setSwapBytes(true);

    // Jpeg images are draw as a set of image block (tiles) called Minimum Coding Units (MCUs)
    // Typically these MCUs are 16x16 pixel blocks
    // Determine the width and height of the right and bottom edge image blocks
    uint32_t min_w = jpg_min(mcu_w, max_x % mcu_w);
    uint32_t min_h = jpg_min(mcu_h, max_y % mcu_h);

    // save the current image block size
    uint32_t win_w = mcu_w;
    uint32_t win_h = mcu_h;

    // save the coordinate of the right and bottom edges to assist image cropping
    // to the screen size
    max_x += xpos;
    max_y += ypos;

    // Fetch data from the file, decode and display
    tft.fillRect(xpos, ypos, JpegDec.width, JpegDec.height, TFT_BLACK);
    while (JpegDec.read()) {   // While there is more data in the file
        pImg = JpegDec.pImage; // Decode a MCU (Minimum Coding Unit, typically a 8x8 or 16x16 pixel block)

        // Calculate coordinates of top left corner of current MCU
        int mcu_x = JpegDec.MCUx * mcu_w + xpos;
        int mcu_y = JpegDec.MCUy * mcu_h + ypos;

        // check if the image block size needs to be changed for the right edge
        if (mcu_x + mcu_w <= max_x) win_w = mcu_w;
        else win_w = min_w;

        // check if the image block size needs to be changed for the bottom edge
        if (mcu_y + mcu_h <= max_y) win_h = mcu_h;
        else win_h = min_h;

        // copy pixels into a contiguous block
        if (win_w != mcu_w) {
            uint16_t *cImg;
            int p = 0;
            cImg = pImg + win_w;
            for (int h = 1; h < win_h; h++) {
                p += mcu_w;
                for (int w = 0; w < win_w; w++) {
                    *cImg = *(pImg + w + p);
                    cImg++;
                }
            }
        }

        // calculate how many pixels must be drawn
        uint32_t mcu_pixels = win_w * win_h;

        // draw image MCU block only if it will fit on the screen
        if ((mcu_x + win_w) <= tft.width() && (mcu_y + win_h) <= tft.height())
            tft.pushImage(mcu_x, mcu_y, win_w, win_h, pImg);
        else if ((mcu_y + win_h) > tft.height())
            JpegDec.abort(); // Image has run off bottom of screen so abort decoding
    }

    tft.setSwapBytes(swapBytes);
}

bool showJpeg(FS &fs, const String &filename, int x, int y, bool center) {
    // record the current time so we can measure how long it takes to draw an image
    uint32_t drawTime = millis();
    File picture;
    if (fs.exists(filename)) picture = fs.open(filename, FILE_READ);
    else return false;

    const size_t data_size = picture.size();

    // Alloc memory into heap
    uint8_t *data_array = new uint8_t[data_size];
    if (data_array == nullptr) {
        // Fail allocating memory
        picture.close();
        delete[] data_array;
        return false;
    }

    uint8_t data;
    int i = 0;
    byte line_len = 0;

    while (picture.available()) {
        data = picture.read();
        data_array[i] = data;
        i++;

        // print array on Serial
        /*
        Serial.print("0x");
        if (abs(data) < 16) {
          Serial.print("0");
        }

        Serial.print(data, HEX);
        Serial.print(","); // Add value and comma
        line_len++;
        if (line_len >= 32) {
          line_len = 0;
          Serial.println();
        }
        */
    }

    picture.close();

    bool decoded = false;
    if (data_array) {
        decoded = JpegDec.decodeArray(data_array, data_size);
    } else {
        displayError(filename + " Fail");
        delay(2500);
        delete[] data_array; // free heap before leaving
        return false;
    }

    if (decoded) {
        if (center) {
            x = x + (tftWidth - JpegDec.width) / 2;
            y = y + (tftHeight - JpegDec.height) / 2;
        }
        jpegRender(x, y);
    }
    // calculate how long it took to draw the image
    drawTime = millis() - drawTime; // Calculate the time it took

    // print the results to the serial port
    Serial.print("Total render time was    : ");
    Serial.print(drawTime);
    Serial.println(" ms");
    Serial.println("=====================================");

    delete[] data_array; // free heap before leaving
    return true;
}

bool showJpeg(const uint8_t *data_array, size_t data_size, int x, int y, bool center) {
    bool decoded = false;
    if (data_array) {
        decoded = JpegDec.decodeArray(data_array, data_size);
    } else {
        return false;
    }

    if (decoded) {
        if (center) {
            x = x + (tftWidth - JpegDec.width) / 2;
            y = y + (tftHeight - JpegDec.height) / 2;
        }
        jpegRender(x, y);
    }

    return true;
}

#if !defined(LITE_VERSION)
// ####################################################################################################
//  Draw a GIF on the TFT
//  derived from
//  https://github.com/bitbank2/AnimatedGIF/blob/master/examples/TFT_eSPI_memory/TFT_eSPI_memory.ino and
//  https://github.com/bitbank2/AnimatedGIF/blob/master/examples/best_practices_example/best_practices_example.ino
// ####################################################################################################

Gif::Gif() : gifPosition(0, 0) {}

Gif::~Gif() {
    if (gif != nullptr) {
        gif->close();
        delete gif;
        gif = nullptr;
    }
}

FS *Gif::GifFs = NULL;

void *Gif::openFile(const char *fname, int32_t *pSize) {
    File GifFile;

    if (GifFs != NULL) {
        GifFile = GifFs->open(fname);
    } else {
        if (SD.exists(fname)) GifFile = SD.open(fname);
        else if (LittleFS.exists(fname)) GifFile = LittleFS.open(fname);
    }

    File *FSGifFile = new File(GifFile);

    if (FSGifFile) {
        *pSize = FSGifFile->size();
        return (void *)FSGifFile;
    }
    return NULL;
}

void Gif::closeFile(void *pHandle) {
    File *f = static_cast<File *>(pHandle);
    if (f != NULL) { f->close(); }
    delete f;
}

int32_t Gif::readFile(GIFFILE *pFile, uint8_t *pBuf, int32_t iLen) {
    int32_t iBytesRead;
    iBytesRead = iLen;
    File *f = static_cast<File *>(pFile->fHandle);
    // Note: If you read a file all the way to the last byte, seek() stops working
    if ((pFile->iSize - pFile->iPos) < iLen)
        iBytesRead = pFile->iSize - pFile->iPos - 1; // <-- ugly work-around
    if (iBytesRead <= 0) return 0;
    iBytesRead = (int32_t)f->read(pBuf, iBytesRead);
    pFile->iPos = f->position();
    return iBytesRead;
}

int32_t Gif::seekFile(GIFFILE *pFile, int32_t iPosition) {
    int i = micros();
    File *f = static_cast<File *>(pFile->fHandle);
    f->seek(iPosition);
    pFile->iPos = (int32_t)f->position();
    i = micros() - i;
    return pFile->iPos;
}

void Gif::GIFDraw(GIFDRAW *pDraw) {
    uint8_t *s;
    uint16_t *d, *usPalette, usTemp[tftWidth];
    int x, y, iWidth;

    GifPosition *position = (GifPosition *)(pDraw->pUser);

    iWidth = pDraw->iWidth;
    if (iWidth > tftWidth) iWidth = tftWidth;
    usPalette = pDraw->pPalette;
    y = pDraw->iY + pDraw->y; // current line

    s = pDraw->pPixels;
    if (pDraw->ucDisposalMethod == 2) { // restore to background color
        for (x = 0; x < iWidth; x++) {
            if (s[x] == pDraw->ucTransparent) s[x] = pDraw->ucBackground;
        }
        pDraw->ucHasTransparency = 0;
    }
    // Apply the new pixels to the main image
    if (pDraw->ucHasTransparency) { // if transparency used
        uint8_t *pEnd, c, ucTransparent = pDraw->ucTransparent;
        int x, iCount;
        pEnd = s + iWidth;
        x = 0;
        iCount = 0; // count non-transparent pixels
        while (x < iWidth) {
            c = ucTransparent - 1;
            d = usTemp;
            while (c != ucTransparent && s < pEnd) {
                c = *s++;
                if (c == ucTransparent) { // done, stop
                    s--;                  // back up to treat it like transparent
                } else {                  // opaque
                    *d++ = usPalette[c];
                    iCount++;
                }
            } // while looking for opaque pixels
            if (iCount) { // any opaque pixels?
                tft.drawPixel(0, 0, 0);
                tft.pushImage(pDraw->iX + x + position->x, y + position->y, iCount, 1, (uint16_t *)usTemp);
                x += iCount;
                iCount = 0;
            }
            // no, look for a run of transparent pixels
            c = ucTransparent;
            while (c == ucTransparent && s < pEnd) {
                c = *s++;
                if (c == ucTransparent) iCount++;
                else s--;
            }
            if (iCount) {
                x += iCount; // skip these
                iCount = 0;
            }
        }
    } else {
        s = pDraw->pPixels;
        // Translate the 8-bit pixels through the RGB565 palette (already byte reversed)
        for (x = 0; x < iWidth; x++) usTemp[x] = usPalette[*s++];
        tft.drawPixel(0, 0, 0);
        tft.pushImage(pDraw->iX + position->x, y + position->y, iWidth, 1, (uint16_t *)usTemp);
    }
} /* GIFDraw() */

bool Gif::openGIF(FS *fs, const char *filename) {
    if (fs != NULL) {
        GifFs = fs;
        if (!fs->exists(filename)) return false;
    } else {
        GifFs = NULL;
    }

    gif = new AnimatedGIF();
    gif->begin(BIG_ENDIAN_PIXELS);
    if (gif->open(filename, openFile, closeFile, readFile, seekFile, GIFDraw)) { return true; }

    log_e("GIF opening error: %d\n", gif->getLastError());
    return false;
}

// Play a single frame
// returns:
// 2 = skipped waiting for another frame
// 1 = good result and more frames exist
// 0 = no more frames exist, a frame may or may not have been played: use getLastError() and look for
// GIF_SUCCESS to know if a frame was played -1 = error
int Gif::playFrame(int x, int y, bool bSync) {
    if (gif == nullptr) return -1;

    gifPosition.x = x;
    gifPosition.y = y;
    return gif->playFrame(bSync, nullptr, &gifPosition);
}

int Gif::getLastError() { return gif->getLastError(); }

/*
 * playDurationMs:
 *  -1 : Play the GIF in an infinite loop
 *  0  : Play the GIF once
 * >0  : Play the GIF for the specified duration in milliseconds
 *       (e.g., 1000 = play for 1 second)
 */
bool showGif(
    FS *fs, const char *filename, int x, int y, bool center, int playDurationMs, bool resetButtonStatus
) {
    if (!fs->exists(filename)) return false;

    Gif gif;
    bool success = gif.openGIF(fs, filename);
    if (!success) { return false; }

    if (center) {
        x = x + (tftWidth - gif.getCanvasWidth()) / 2;
        y = y + (tftHeight - gif.getCanvasHeight()) / 2;
    }

    int result = 0;
    long timeStart = millis();
    do {
        result = gif.playFrame(x, y);
        if (result == -1) log_e("GIF playFrame error: %d\n", gif.getLastError());

        if (check(AnyKeyPress, resetButtonStatus)) break;

        if (playDurationMs > 0 && (millis() - timeStart) > playDurationMs) break;
        if (playDurationMs == 0 && result == 0) break;
    } while (result >= 0);

    return true;
}
#endif
/***************************************************************************************
** Function name: getComplementaryColor2
** Description:   Get simple complementary color in RGB565 format
***************************************************************************************/
uint16_t getComplementaryColor2(uint16_t color) {
    int r = 31 - ((color >> 11) & 0x1F);
    int g = 63 - ((color >> 5) & 0x3F);
    int b = 31 - (color & 0x1F);
    return (r << 11) | (g << 5) | b;
}
/***************************************************************************************
** Function name: getComplementaryColor
** Description:   Get complementary color in RGB565 format
***************************************************************************************/
uint16_t getComplementaryColor(uint16_t color) {
    double r = ((color >> 11) & 0x1F) / 31.0;
    double g = ((color >> 5) & 0x3F) / 63.0;
    double b = (color & 0x1F) / 31.0;

    double cmax = fmax(r, fmax(g, b));
    double cmin = fmin(r, fmin(g, b));
    double delta = cmax - cmin;

    double hue = 0.0;
    if (delta == 0) hue = 0.0;
    else if (cmax == r) hue = 60 * fmod((g - b) / delta, 6);
    else if (cmax == g) hue = 60 * ((b - r) / delta + 2);
    else hue = 60 * ((r - g) / delta + 4);

    if (hue < 0) hue += 360;

    double lightness = (cmax + cmin) / 2;
    double saturation = (delta == 0) ? 0 : delta / (1 - std::abs(2 * lightness - 1));

    double compHue = fmod(hue + 180, 360);

    double c = (1 - std::abs(2 * lightness - 1)) * saturation;
    double x = c * (1 - std::abs(fmod(compHue / 60, 2) - 1));
    double m = lightness - c / 2;

    double compR = 0, compG = 0, compB = 0;
    if (compHue >= 0 && compHue < 60) {
        compR = c;
        compG = x;
    } else if (compHue >= 60 && compHue < 120) {
        compR = x;
        compG = c;
    } else if (compHue >= 120 && compHue < 180) {
        compG = c;
        compB = x;
    } else if (compHue >= 180 && compHue < 240) {
        compG = x;
        compB = c;
    } else if (compHue >= 240 && compHue < 300) {
        compB = c;
        compR = x;
    } else {
        compB = x;
        compR = c;
    }

    uint16_t compl_color = uint8_t(compR * 31) << 11 | uint8_t(compG * 63) << 5 | uint8_t(compB * 31);

    // change black color
    if (compl_color == 0) compl_color = color - 0x1111;

    return compl_color;
}

/***************************************************************************************
** Function name: getColorVariation
** Description:   Get a variation of color in RGB565 format
***************************************************************************************/
uint16_t getColorVariation(uint16_t color, int delta, int direction) {
    uint8_t r = ((color >> 11) & 0x1F);
    uint8_t g = ((color >> 5) & 0x3F);
    uint8_t b = (color & 0x1F);

    float brightness = 0.299 * r / 31 + 0.587 * g / 63 + 0.114 * b / 31;

    if (direction < 0 || (direction == 0 && brightness >= 0.5)) {
        r = max(0, r - delta);
        g = max(0, g - 2 * delta);
        b = max(0, b - delta);
    } else {
        r = min(31, r + delta);
        g = min(63, g + 2 * delta);
        b = min(31, b + delta);
    }

    uint16_t compl_color = r << 11 | g << 5 | b;

    return compl_color;
}

uint16_t blendColors(uint16_t a, uint16_t b, uint8_t t) {
    int ar = (a >> 11) & 0x1f, ag = (a >> 5) & 0x3f, ab = a & 0x1f;
    int br = (b >> 11) & 0x1f, bg = (b >> 5) & 0x3f, bb = b & 0x1f;
    int r = ar + (br - ar) * t / 255;
    int g = ag + (bg - ag) * t / 255;
    int bl = ab + (bb - ab) * t / 255;
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

void buildHeatPalette(uint16_t *lut, uint8_t n) {
    if (!lut || n < 2) return;
    uint16_t bg = bruceConfig.bgColor;
    uint16_t pri = bruceConfig.priColor;
    uint16_t hot = blendColors(pri, TFT_WHITE, 150);

    lut[0] = bg;
    for (uint8_t i = 1; i < n; i++) {
        int t = i * 255 / (n - 1);
        // ramp to the primary for the lower two thirds, then burn toward the
        // highlight so strong signals stay readable against a busy plot
        lut[i] = (t < 170) ? blendColors(bg, pri, 55 + t * 200 / 255)
                           : blendColors(pri, hot, (t - 170) * 255 / 85);
    }
}

// Draw BITMAP files
// These read 16- and 32-bit types from the SD card file.
// BMP data is stored little-endian, Arduino is little-endian too.
// May need to reverse subscript order if porting elsewhere.

uint16_t read16(fs::File &f) {
    uint16_t result = 0;                // Initialize to prevent undefined behavior
    ((uint8_t *)&result)[0] = f.read(); // LSB
    ((uint8_t *)&result)[1] = f.read(); // MSB
    return result;
}

uint32_t read32(fs::File &f) {
    uint32_t result = 0;                // Initialize to prevent undefined behavior
    ((uint8_t *)&result)[0] = f.read(); // LSB
    ((uint8_t *)&result)[1] = f.read();
    ((uint8_t *)&result)[2] = f.read();
    ((uint8_t *)&result)[3] = f.read(); // MSB
    return result;
}
bool drawBmp(FS &fs, const String &filename, int x, int y, bool center) {
    if ((x >= tft.width()) || (y >= tft.height())) return false;
    uint32_t startTime = millis();

    File bmpFS;

    // Open requested file on SD card
    bmpFS = fs.open(filename, "r");

    if (!bmpFS) {
        Serial.print("File not found");
        goto ERROR;
    }

    uint32_t seekOffset;
    uint16_t w, h, row, col;
    uint8_t r, g, b;

    if (read16(bmpFS) == 0x4D42) {
        read32(bmpFS);
        read32(bmpFS);
        seekOffset = read32(bmpFS);
        read32(bmpFS);
        w = read32(bmpFS);
        h = read32(bmpFS);
        if (center) {
            x = x + (tftWidth - w) / 2;
            y = y + (tftHeight - h) / 2;
        }

        if ((read16(bmpFS) == 1) && (read16(bmpFS) == 24) && (read32(bmpFS) == 0)) {
            y += h - 1;

            bool oldSwapBytes = tft.getSwapBytes();
            tft.setSwapBytes(true);
            bmpFS.seek(seekOffset);

            uint16_t padding = (4 - ((w * 3) & 3)) & 3;
            uint8_t lineBuffer[w * 3 + padding];

            for (row = 0; row < h; row++) {

                bmpFS.read(lineBuffer, sizeof(lineBuffer));
                uint8_t *bptr = lineBuffer;
                uint16_t *tptr = (uint16_t *)lineBuffer;
                // Convert 24 to 16-bit colours
                for (uint16_t col = 0; col < w; col++) {
                    b = *bptr++;
                    g = *bptr++;
                    r = *bptr++;
                    *tptr++ = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
                }

                // Push the pixel row to screen, pushImage will crop the line if needed
                // y is decremented as the BMP image is drawn bottom up
                tft.drawPixel(
                    0, 0, 0
                ); // shared TFT_Spi devices struggle to work, need call a line first sometimes
                tft.pushImage(x, y--, w, 1, (uint16_t *)lineBuffer);
            }
            tft.setSwapBytes(oldSwapBytes);
            Serial.print("BMP Loaded in ");
            Serial.print(millis() - startTime);
            Serial.println(" ms");
        } else {
            goto ERROR;
        }
    } else {
    ERROR:
        Serial.println("BMP format not recognized.");
        bmpFS.close();
        return false;
    }
    bmpFS.close();
    return true;
}

bool drawImg(
    FS &fs, const String &filename, int x, int y, bool center, int playDurationMs, bool resetButtonStatus
) {
    String ext = filename.substring(filename.lastIndexOf('.'));
    ext.toLowerCase();
    uint8_t fls = 2;         // 2 for Little FS
    if (&fs == &SD) fls = 0; // 0 for SD
    tft.imageToBin(fls, filename, x, y, center, playDurationMs);
    if (ext.endsWith("jpg") || ext.endsWith("jpeg")) return showJpeg(fs, filename, x, y, center);
    else if (ext.endsWith("bmp")) return drawBmp(fs, filename, x, y, center);
    else if (ext.endsWith("png")) return drawPNG(fs, filename, x, y, center);

#if !defined(LITE_VERSION)

    else if (ext.endsWith("gif"))
        return showGif(&fs, filename.c_str(), x, y, center, playDurationMs, resetButtonStatus);
#endif
    else log_e("Image not supported");

    return false;
}

#if !defined(LITE_VERSION)
/// Draw PNG files

#include <PNGdec.h>
#if TFT_WIDTH > TFT_HEIGHT
#define MAX_IMAGE_WIDTH TFT_WIDTH
#else
#define MAX_IMAGE_WIDTH TFT_HEIGHT
#endif
PNG *png = nullptr;
// Optional pointer to write decoded lines into a cached BIN file
static File *pngBinOut = nullptr;
static bool pngCacheOnly = false;
// Optionally use heap capabilities on ESP32 to pick the best memory region for the decoder
#if defined(ESP32)
#include <esp_heap_caps.h>
#endif
// Functions to access a file on the SD card
File myfile;
FS *_fs;

void *myOpen(const char *filename, int32_t *size) {
    // Serial.printf("Attempting to open %s\n", filename);
    myfile = _fs->open(filename);
    *size = myfile.size();
    return &myfile;
}
void myClose(void *handle) {
    if (myfile) myfile.close();
}
int32_t myRead(PNGFILE *handle, uint8_t *buffer, int32_t length) {
    if (!myfile) return 0;
    return myfile.read(buffer, length);
}
int32_t mySeek(PNGFILE *handle, int32_t position) {
    if (!myfile) return 0;
    return myfile.seek(position);
}
// Function to draw pixels to the display
int16_t xpos = 0;
int16_t ypos = 0;
int PNGDraw(PNGDRAW *pDraw) {
    uint16_t usPixels[MAX_IMAGE_WIDTH];
    // static uint16_t dmaBuffer[MAX_IMAGE_WIDTH]; // static so buffer persists after fn exit
    uint8_t r = ((uint16_t)bruceConfig.bgColor & 0xF800) >> 8;
    uint8_t g = ((uint16_t)bruceConfig.bgColor & 0x07E0) >> 3;
    uint8_t b = ((uint16_t)bruceConfig.bgColor & 0x001F) << 3;
    png->getLineAsRGB565(pDraw, usPixels, PNG_RGB565_BIG_ENDIAN, b << 16 | g << 8 | r);
    if (!pngCacheOnly) {
        tft.drawPixel(0, 0, 0);
        tft.drawPixel(0, 0, 0);
        tft.pushImage(xpos, ypos + pDraw->y, pDraw->iWidth, 1, usPixels);
    }
    if (pngBinOut) { pngBinOut->write((uint8_t *)usPixels, pDraw->iWidth * sizeof(uint16_t)); }
    return 1;
}

// Build a cache path alongside the PNG: <dir>/tmp/<basename>.bin
static String buildPngBinPath(const String &pngPath) {
    int slash = pngPath.lastIndexOf('/');
    String dir = (slash >= 0) ? pngPath.substring(0, slash) : "";
    String name = pngPath.substring(slash + 1);
    int dot = name.lastIndexOf('.');
    if (dot > 0) name = name.substring(0, dot);

    String tmpDir = dir.length() ? dir + "/tmp" : "/tmp";
    if (!tmpDir.startsWith("/")) tmpDir = "/" + tmpDir;

    return tmpDir + "/" + name + ".bin";
}

static bool ensureTmpDir(FS &fs, const String &binPath) {
    int slash = binPath.lastIndexOf('/');
    if (slash < 0) return false;
    String dir = binPath.substring(0, slash);
    if (fs.exists(dir)) return true;
    return fs.mkdir(dir);
}

// Render a previously cached BIN (RGB565 LE with 2-byte width/height header)
static bool drawPngBin(FS &fs, const String &binPath, int x, int y, bool center) {
    File f = fs.open(binPath, FILE_READ);
    if (!f) return false;

    uint16_t w = 0, h = 0;
    if (f.read((uint8_t *)&w, sizeof(uint16_t)) != sizeof(uint16_t) ||
        f.read((uint8_t *)&h, sizeof(uint16_t)) != sizeof(uint16_t)) {
        f.close();
        return false;
    }

    if (center) {
        x = x + (tftWidth - w) / 2;
        y = y + (tftHeight - h) / 2;
    }

    if (x >= tft.width() || y >= tft.height()) {
        f.close();
        return false;
    }

    std::unique_ptr<uint16_t[]> line(new (std::nothrow) uint16_t[w]);
    if (!line) {
        f.close();
        return false;
    }

    size_t rowBytes = w * sizeof(uint16_t);
    for (uint16_t row = 0; row < h; ++row) {
        if (f.read((uint8_t *)line.get(), rowBytes) != rowBytes) {
            f.close();
            return false;
        }
        tft.pushImage(x, y + row, w, 1, line.get());
    }

    f.close();
    return true;
}

bool drawPNG(FS &fs, const String &filename, int x, int y, bool center) {
    if ((x >= tft.width()) || (y >= tft.height())) return false;
    _fs = &fs;
    uint32_t dt = millis();

    String binPath = buildPngBinPath(filename);
    if (fs.exists(binPath)) {
        if (pngCacheOnly) return true; // cache already ready
        if (drawPngBin(fs, binPath, x, y, center)) return true;
        fs.remove(binPath); // stale cache, fall back to decode
    }

    // Allocate decoder only while drawing, then release to keep RAM available for Wi-Fi/AP usage
#if defined(ESP32)
    bool usedHeapCaps = true;
    void *mem = psramFound() ? heap_caps_malloc(sizeof(PNG), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
                             : heap_caps_malloc(sizeof(PNG), MALLOC_CAP_8BIT);
    if (!mem) {
        mem = malloc(sizeof(PNG));
        usedHeapCaps = false;
    }
#else
    void *mem = malloc(sizeof(PNG));
#endif
#if !defined(ESP32)
    bool usedHeapCaps = false;
#endif

    if (!mem) {
        Serial.println("Fail alloc PNG!");
        bruceConfig.theme.label = true;
        return false;
    }

    png = new (mem) PNG();
    int16_t rc = png->open(filename.c_str(), myOpen, myClose, myRead, mySeek, PNGDraw);
    if (rc == PNG_SUCCESS) {
        // Serial.printf("image specs: (%d x %d), %d bpp, pixel type: %d\n", png->getWidth(),
        // png->getHeight(), png->getBpp(), png->getPixelType());

        File binFile;
        if (ensureTmpDir(fs, binPath)) {
            binFile = fs.open(binPath, FILE_WRITE);
            if (binFile) {
                uint16_t w = png->getWidth();
                uint16_t h = png->getHeight();
                binFile.write((uint8_t *)&w, sizeof(uint16_t));
                binFile.write((uint8_t *)&h, sizeof(uint16_t));
                pngBinOut = &binFile;
            }
        }

        if (center) {
            xpos = x + (tftWidth - png->getWidth()) / 2;
            ypos = y + (tftHeight - png->getHeight()) / 2;
        }

        if (png->getWidth() > MAX_IMAGE_WIDTH) {
            Serial.println("Image too wide for allocated line buffer size!");
        } else {
            rc = png->decode(NULL, 0);
            png->close();
        }

        if (pngBinOut) {
            pngBinOut->close();
            pngBinOut = nullptr;
        } else {
            if (fs.exists(binPath) && rc != PNG_SUCCESS) fs.remove(binPath);
        }
        if (rc != PNG_SUCCESS && fs.exists(binPath)) { fs.remove(binPath); }

        // How long did rendering take...
        Serial.print("PNG Loaded in ");
        Serial.print(millis() - dt);
        Serial.println("ms");
    } else {
        // Decode/open failed, ensure no stale cache
        if (fs.exists(binPath)) fs.remove(binPath);
    }

    // Destroy placement-new object and free memory so RAM is available after rendering
    png->~PNG();
#if defined(ESP32)
    if (usedHeapCaps) heap_caps_free(mem);
    else free(mem);
#else
    free(mem);
#endif
    png = nullptr;

    return rc == PNG_SUCCESS;
}

// Prepare (or verify) the cached BIN for a PNG without rendering it on screen
bool preparePngBin(FS &fs, const String &filename) {
    bool previous = pngCacheOnly;
    pngCacheOnly = true;
    bool ok = drawPNG(fs, filename, 0, 0, false);
    pngCacheOnly = previous;
    return ok;
}
#else
bool preparePngBin(FS &fs, const String &filename) {
    log_w("PNG: Not supported in this version");
    return true;
}
bool drawPNG(FS &fs, const String &filename, int x, int y, bool center) {
    log_w("PNG: Not supported in this version");
    return false;
}
#endif
