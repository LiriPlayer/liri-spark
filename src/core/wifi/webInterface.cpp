#include "webInterface.h"
#include "core/display.h"    // using displayRedStripe as error msg
#include "core/mykeyboard.h" // using keyboard when calling rename
#include "core/passwords.h"
#include "core/ram_profile.h"
#include "core/sd_functions.h" // using sd functions called to rename and manage sd files
#include "core/serialcmds.h"
#include "core/settings.h"
#include "core/utils.h"
#include "core/wifi/wifi_common.h" // using common wifisetup
#include "esp_task_wdt.h"
#include "webFiles.h"
#include <MD5Builder.h>
#include <cstddef>
#include <esp32-hal-psram.h>
#include <esp_heap_caps.h>
#include <globals.h>
#include <new>
#include "miniz.h" // tinfl from the ROM

File uploadFile;
FS _webFS = LittleFS;
// WiFi as a Client
const int default_webserverporthttp = 80;

// WiFi as an Access Point
IPAddress AP_GATEWAY(172, 0, 0, 1); // Gateway

WebUiServer *server = nullptr; // initialise webserver
const char *host = "bruce";
String uploadFolder = "";
static bool mdnsRunning = false;

// Weg 2: der synchrone WebServer muss gepumpt werden. Eine eigene Task uebernimmt handleClient()
// (wie frueher die AsyncTCP-Task), damit die WebUI auch im Hintergrund bedient wird. Prioritaet 1
// (unter dem Haupt-Loop = 2), Kern 1 wie CONFIG_ASYNC_TCP_RUNNING_CORE, 8 KB Stack (die AsyncTCP-
// Task lief mit 4 KB -> reicht fuer die Handler inkl. parseSerialCommand).
static TaskHandle_t webUiPumpTask = nullptr;
static volatile bool webUiPumpRun = false;

// upload-Zustand (synchroner Upload laeuft ueber mehrere handleClient()-Aufrufe)
static bool uploadAuthorized = false;
static int uploadChunkNo = 0;

static bool checkUserWebAuth(bool onFailureReturnLoginPage = false);

static void webUiPumpLoop(void *) {
    while (webUiPumpRun && server) {
        server->handleClient();
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    webUiPumpTask = nullptr;
    vTaskDelete(nullptr);
}

// Generate random token
String generateToken(int length = 24) {
    String token = "";
    const char charset[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    for (int i = 0; i < length; i++) { token += charset[random(0, sizeof(charset) - 1)]; }
    return token;
}

/**********************************************************************
**  Function: stopWebUi
**  Turn off the WebUI
**********************************************************************/
void stopWebUi() {
    tft.setLogging(false);
    isWebUIActive = false;

    // Weg 2: erst die Pump-Task sauber beenden, danach den Server freigeben (sonst ruft die Task
    // handleClient() auf einem schon freigegebenen Objekt auf).
    webUiPumpRun = false;
    for (int i = 0; i < 200 && webUiPumpTask; i++) vTaskDelay(pdMS_TO_TICKS(5)); // max. ~1 s warten

    if (server) {
        server->stop(); // Weg 2: synchron -> Port 80 SOFORT frei (SO_REUSEADDR)
        server->~WebUiServer();
        free(server);
        server = nullptr;
    }
    if (mdnsRunning) {
        MDNS.end();
        mdnsRunning = false;
    }
}

/**********************************************************************
**  Function: cleanlyStopWebUiForWiFiFeature
**  Cleanly stop WebUI and AP mode before starting a WiFi feature
**  This prevents WiFi mode conflicts when features need exclusive control
**********************************************************************/
void cleanlyStopWebUiForWiFiFeature() {
    // Only proceed if WebUI is active
    if (!isWebUIActive && !server) { return; }

    // Brief notification (non-blocking)
    Serial.println("Stopping WebUI for WiFi feature...");

    // Stop the WebUI
    if (server) {
        stopWebUi();
        // Give the web server time to fully shut down
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    // Disconnect WiFi AP mode if it's the WebUI's AP
    // Check if we're in AP or APSTA mode (used by WebUI)
    wifi_mode_t currentMode = WiFi.getMode();
    if (currentMode == WIFI_MODE_AP || currentMode == WIFI_MODE_APSTA) {
        wifiDisconnect();
        // Give WiFi time to fully disconnect
        vTaskDelay(pdMS_TO_TICKS(250));
    }

    Serial.println("WebUI stopped, starting WiFi feature...");
}
/**********************************************************************
**  Function: loopOptionsWebUi
**  Display options to launch the WebUI
**********************************************************************/
void loopOptionsWebUi() {
    if (isWebUIActive) {
        bool opt = WiFi.getMode() - 1;
        options = {
            {"Stop WebUI", stopWebUi},
            {"WebUi screen", lambdaHelper(startWebUi, opt)}
        };
        addOptionToMainMenu();
        loopOptions(options);
        return;
    }
    options = {
        {"my Network", lambdaHelper(startWebUi, false)},
        {"AP mode",    lambdaHelper(startWebUi, true) },
    };

    loopOptions(options);
    // On fail installing will run the following line
}

/**********************************************************************
**  Function: humanReadableSize
** Make size of files human readable
** source: https://github.com/CelliesProjects/minimalUploadAuthESP32
**********************************************************************/
String humanReadableSize(uint64_t bytes) {
    if (bytes < 1024) return String(bytes) + " B";
    else if (bytes < (1024 * 1024)) return String(bytes / 1024.0) + " kB";
    else if (bytes < (1024 * 1024 * 1024)) return String(bytes / 1024.0 / 1024.0) + " MB";
    else return String(bytes / 1024.0 / 1024.0 / 1024.0) + " GB";
}

/**********************************************************************
**  Function: listFiles
**  list all of the files, if ishtml=true, return html rather than simple text
**********************************************************************/
String listFiles(FS &fs, const String &folder) {
    // log_i("Listfiles Start");
    String returnText = "pa:" + folder + ":0\n";
    // Serial.println("Listing files stored on SD");

    _webFS = fs;

    File root = fs.open(folder);
    uploadFolder = folder;

    while (true) {
        bool isDir;
        String fullPath = root.getNextFileName(&isDir);
        String nameOnly = fullPath.substring(fullPath.lastIndexOf("/") + 1);
        if (fullPath == "") { break; }
        // Serial.printf("Path: %s (isDir: %d)\n", fullPath.c_str(), isDir);

        if (esp_get_free_heap_size() > (String("Fo:" + nameOnly + ":0\n").length()) + 1024) {
            if (isDir) {
                // Serial.printf("Directory: %s\n", fullPath.c_str());
                returnText += "Fo:" + nameOnly + ":0\n";
            } else {
                // For files, we need to get the size, so we open the file briefly
                // Serial.printf("Opening file for size check: %s\n", fullPath.c_str());
                File file = fs.open(fullPath);
                // Serial.printf("File size: %llu bytes\n", file.size());
                if (file) {
                    returnText += "Fi:" + nameOnly + ":" + humanReadableSize(file.size()) + "\n";
                    file.close();
                }
            }
        } else break;
        delay(1);
    }
    root.close();
    // log_i("ListFiles End");
    return returnText;
}

/**********************************************************************
**  Function: checkUserWebAuth
** used by server->on functions to discern whether a user has the correct
** httpapitoken OR is authenticated by username and password
**********************************************************************/
static bool checkUserWebAuth(bool onFailureReturnLoginPage) {
    if (server->hasHeader("Cookie")) {
        String c = server->header("Cookie");
        int idx = c.indexOf("BRUCESESSION=");
        if (idx != -1) {
            int start = idx + 13;
            int end = c.indexOf(';', start);
            if (end == -1) end = c.length();
            String token = c.substring(start, end);
            if (bruceConfig.isValidWebUISession(token)) { return true; }
        }
    }
    if (onFailureReturnLoginPage) {
        serveWebUIFile("login.html", "text/html", true, login_html, login_html_size);
    } else {
        server->send(401, "text/plain", "Unauthorized");
    }
    return false;
}

/**********************************************************************
**  Function: createDirRecursive
** Create folders recursivelly
**********************************************************************/
void createDirRecursive(const String &path, FS fs) {
    String currentPath = "";
    int startIndex = 0;
    // Serial.print("Verifying folder: ");
    // Serial.println(path);

    while (startIndex < path.length()) {
        int endIndex = path.indexOf("/", startIndex);
        if (endIndex == -1) endIndex = path.length();

        currentPath += path.substring(startIndex, endIndex);
        if (currentPath.length() > 0) {
            if (!fs.exists(currentPath)) {
                fs.mkdir(currentPath);
                // Serial.print("Creating folder: ");
                // Serial.println(currentPath);
            }
        }

        if (endIndex < path.length()) { currentPath += "/"; }
        startIndex = endIndex + 1;
    }
}
/**********************************************************************
**  Function: handleUpload
** handles uploads to the filserver (Weg 2: synchroner HTTPUpload-Automat)
**********************************************************************/
void handleUpload() {
    HTTPUpload &up = server->upload();

    if (up.status == UPLOAD_FILE_START) {
        uploadAuthorized = checkUserWebAuth(); // liest den Cookie-Header (collectHeaders)
        uploadChunkNo = 0;
        if (!uploadAuthorized) return;
        if (uploadFolder == "/") uploadFolder = "";
        String filename = up.filename;
        if (server->hasArg("password")) filename = filename + ".enc";
        // Serial.println("File: " + uploadFolder + "/" + filename);
        String relativePath = filename;
        String fullPath = uploadFolder + "/" + relativePath;
        String dirPath = fullPath.substring(0, fullPath.lastIndexOf("/"));
        if (dirPath.length() > 0) { createDirRecursive(dirPath, _webFS); }
        uploadFile = _webFS.open(uploadFolder + "/" + filename, "w");
    } else if (up.status == UPLOAD_FILE_WRITE) {
        if (!uploadAuthorized) return;
        if (up.currentSize) {
            if (server->hasArg("password")) {
                // encryption requested
                if (uploadChunkNo != 0) {
                    // TODO: handle multiple chunks (synchron koennen wir mittendrin nicht antworten)
                    return;
                } else uploadChunkNo += 1;
                String enc_password = server->arg("password");
                // upload chunk is not NUL-terminated: honour currentSize
                String plaintext = String((const char *)up.buf, up.currentSize);
                String cyphertxt = encryptString(plaintext, enc_password);
                if (cyphertxt == "") { return; }
                if (uploadFile) uploadFile.write((const uint8_t *)cyphertxt.c_str(), cyphertxt.length());
            } else {
                if (uploadFile) uploadFile.write(up.buf, up.currentSize);
            }
        }
    } else if (up.status == UPLOAD_FILE_END || up.status == UPLOAD_FILE_ABORTED) {
        // close the file handle as the upload is now done
        if (uploadFile) uploadFile.close();
    }
}

/**********************************************************************
**  Liri Spark 26.12.2026: videos from the WebUI (video.js). The file is the plain request body (the multipart
**  parser goes byte by byte), path in the header X-Path. Written to <name>.part and renamed when complete.
**  Ausfall: connection lost, card full or removed -> .part is deleted, the browser gets an error text.
**********************************************************************/
static File rawFile;
static String rawPath;
static bool rawAuth = false, rawOk = false;
static void handleRawUpload() {
    HTTPRaw &r = server->raw();
    if (r.status == RAW_START) {
        rawOk = false;
        rawAuth = checkUserWebAuth();
        rawPath = WebServer::urlDecode(server->header("X-Path"));
        if (!rawAuth || !rawPath.startsWith("/") || rawPath.indexOf("..") >= 0 || !setupSdCard()) return;
        createDirRecursive(rawPath.substring(0, rawPath.lastIndexOf('/')), SD);
        rawFile = SD.open(rawPath + ".part", FILE_WRITE);
        rawOk = (bool)rawFile;
        if (rawOk) rawFile.setBufferSize(16384);
    } else if (r.status == RAW_WRITE) {
        if (rawOk && rawFile.write(r.buf, r.currentSize) != r.currentSize) rawOk = false;
    } else {
        const bool end = r.status == RAW_END;
        if (rawFile) {
            rawFile.close();
            File f = SD.open(rawPath + ".part");
            if (!f || f.size() != r.totalSize) rawOk = false;
            if (f) f.close();
        }
        if (end && rawOk) {
            if (SD.exists(rawPath)) SD.remove(rawPath);
            rawOk = SD.rename(rawPath + ".part", rawPath);
        } else rawOk = false;
        if (!rawOk && rawAuth) SD.remove(rawPath + ".part");
    }
}

// Converter for people who put the card into the PC: the same script as in the WebUI as one page.
// Written once (and again when the firmware brings a new version).
bool ultraWriteConverter(const char *path) {
    const uint8_t *z = video_js;
    const uint32_t zn = video_js_size;
    uint32_t p = 10;
    if (z[3] & 8) while (p < zn && z[p++]) {} // file name in the gzip header
    const uint32_t n = z[zn - 4] | z[zn - 3] << 8 | z[zn - 2] << 16 | (uint32_t)z[zn - 1] << 24;
    // The checksum of the script stands in the page: a new version of the same length is noticed too.
    const uint32_t crc = z[zn - 8] | z[zn - 7] << 8 | z[zn - 6] << 16 | (uint32_t)z[zn - 5] << 24;
    char kHead[256], old[256];
    const size_t hn = snprintf(kHead, sizeof(kHead),
                               "<!doctype html><meta charset=\"utf-8\"><meta name=\"fassung\" content=\"%08lx\">"
                               "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
                               "<title>Video f\u00fcr die Uhr</title><body><script>", (unsigned long)crc);
    static const char kTail[] = "\nUhrVideo.page()</script>";
    const size_t want = hn + n + sizeof(kTail) - 1;
    File f = SD.open(path, FILE_READ);
    if (f) {
        const bool same = f.size() == want && f.read((uint8_t *)old, hn) == hn && !memcmp(old, kHead, hn);
        f.close();
        if (same) return true;
    }
    if (n > 200000) return false;
    uint8_t *out = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    tinfl_decompressor *d = (tinfl_decompressor *)heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM);
    bool ok = out && d;
    if (ok) {
        tinfl_init(d);
        size_t in = zn - p - 8, got = n;
        ok = tinfl_decompress(d, z + p, &in, out, out, &got, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF) == TINFL_STATUS_DONE && got == n;
    }
    if (ok) {
        f = SD.open(path, FILE_WRITE);
        ok = f && f.write((const uint8_t *)kHead, hn) == hn && f.write(out, n) == n &&
             f.write((const uint8_t *)kTail, sizeof(kTail) - 1) == sizeof(kTail) - 1;
        if (f) f.close();
        if (!ok) SD.remove(path);
    }
    if (d) heap_caps_free(d);
    if (out) heap_caps_free(out);
    Serial.printf("[Video] converter page %s: %s\n", path, ok ? "written" : "failed");
    return ok;
}

void notFound() { server->send(404, "text/plain", "Nothing in here Sharky"); }

/**********************************************************************
**  Function: drawWebUiScreen
**  Draw information on screen of WebUI.
**********************************************************************/
void drawWebUiScreen(bool mode_ap) {
    drawMainBorderWithTitle("WebUI", true);

    String txt;
    if (!mode_ap) txt = WiFi.localIP().toString();
    else txt = WiFi.softAPIP().toString();

    int padX = 14;
    int currentY = 55;

    tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
    tft.setTextSize(FP);

    if (mode_ap) {
        tft.setCursor(padX, currentY);
        tft.print("Net: BruceNet/brucenet");
        currentY += LH * FP + 6;
    }

    tft.setCursor(padX, currentY);
    if (mdnsRunning) tft.print("Url: http://bruce.local");
    currentY += LH * FP + 6;

    tft.setCursor(padX, currentY);
    tft.print("IP:  " + txt);
    currentY += LH * FP + 6;

    tft.setCursor(padX, currentY);
    tft.print("Usr: " + String(bruceConfig.webUI.user));
    currentY += LH * FP + 6;

    tft.setCursor(padX, currentY);
    tft.print("Pwd: " + String(bruceConfig.webUI.pwd));

    tft.setTextColor(TFT_RED, bruceConfig.bgColor);
    tft.setTextSize(FP);
    tft.drawCentreString("press Esc to stop", tftWidth / 2, tftHeight - 2 * LH * FP - 5, 1);

#if defined(HAS_TOUCH)
    TouchFooter();
#endif
}

/**********************************************************************
**  Function: color565ToWebHex
**  convert 565 color to web hex format for theme purposes
**********************************************************************/
String color565ToWebHex(uint16_t color565) {
    // Extract RGB components from 565
    uint8_t r = (color565 >> 11) & 0x1F;
    uint8_t g = (color565 >> 5) & 0x3F;
    uint8_t b = color565 & 0x1F;

    // Scale up to 8 bits
    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);

    char hex[8];
    snprintf(hex, sizeof(hex), "#%02X%02X%02X", r, g, b);
    return String(hex);
}

/**********************************************************************
**  Function: serveWebUIFile
**  serves files for WebUI and checks for custom WebUI files
**********************************************************************/
void serveWebUIFile(const String &filename, const char *contentType) {
    serveWebUIFile(filename, contentType, false, nullptr, 0);
}
void serveWebUIFile(
    const String &filename, const char *contentType, bool gzip, const uint8_t *originaFile,
    uint32_t originalFileSize
) {
    FS *fs = NULL;
    if (setupSdCard()) {
        if (SD.exists("/BruceWebUI/" + filename)) fs = &SD;
    } else if (LittleFS.exists("/BruceWebUI/" + filename)) {
        fs = &LittleFS;
    }

    server->sendHeader("Access-Control-Allow-Origin", "*");

    if (fs) {
        File f = fs->open("/BruceWebUI/" + filename, FILE_READ);
        if (f) {
            server->streamFile(f, String(contentType));
            f.close();
        } else {
            server->send(404, "text/plain", "Not found");
        }
        return;
    }

    if (filename == "theme.css") {
        String css = ":root{--color:" + color565ToWebHex(bruceConfig.priColor) +
                     ";--sec-color:" + color565ToWebHex(bruceConfig.secColor) +
                     ";--background:" + color565ToWebHex(bruceConfig.bgColor) + ";}";
        server->send(200, "text/css", css);
        return;
    }

    if (gzip) server->sendHeader("Content-Encoding", "gzip");
    server->send_P(200, contentType, (PGM_P)originaFile, originalFileSize);
}

/**********************************************************************
**  Function: startMdnsResponder
**  Try to start mDNS only if there is enough internal heap available
**********************************************************************/
static bool startMdnsResponder() {
    // Im AP-Modus kein mDNS: der ESP32-mDNS belegt internen Heap, der beim AP-Start knapp ist
    // (DHCP-Server brauchen ihn zuerst). mDNS/bruce.local lohnt nur im STA-Netz.
    if (WiFi.getMode() == WIFI_MODE_AP) {
        RAM_LOG("MDNS skipped (AP)");
        return false;
    }
    RAM_LOG("before MDNS");

    if (!MDNS.begin(host)) {
        RAM_LOG("MDNS failed");
        Serial.printf("Error setting up MDNS responder!\n");
        return false;
    }

    RAM_LOG("after MDNS");
    return true;
}

/**********************************************************************
**  Function: configureWebServer
**  configure web server
**********************************************************************/
void configureWebServer() {
    mdnsRunning = startMdnsResponder();

    // Weg 2: der synchrone WebServer liefert nur Header aus, die ausdruecklich gesammelt werden.
    static const char *headerKeys[] = {"Cookie", "X-Path"};
    server->collectHeaders(headerKeys, 2);

    server->onNotFound(notFound);

    // Index
    server->on("/", HTTP_GET, []() {
        if (checkUserWebAuth(true)) { serveWebUIFile("index.html", "text/html", true, index_html, index_html_size); }
    });

    // Login
    server->on("/login", HTTP_POST, []() {
        if (server->hasArg("username") && server->hasArg("password")) {
            String username = server->arg("username");
            String password = server->arg("password");

            if (username == bruceConfig.webUI.user && password == bruceConfig.webUI.pwd) {
                String token = generateToken();
                server->sendHeader("Location", "/");
                server->sendHeader("Set-Cookie", "BRUCESESSION=" + token + "; Path=/; HttpOnly");
                server->send(302, "text/plain", "");
                bruceConfig.addWebUISession(token);
                return;
            }
        }
        server->sendHeader("Location", "/?failed");
        server->send(302, "text/plain", "");
    });

    // Logout
    server->on("/logout", HTTP_GET, []() {
        if (server->hasHeader("Cookie")) {
            String c = server->header("Cookie");
            int idx = c.indexOf("BRUCESESSION=");
            if (idx != -1) {
                int start = idx + 13;
                int end = c.indexOf(';', start);
                if (end == -1) end = c.length();
                String token = c.substring(start, end);
                bruceConfig.removeWebUISession(token);
            }
        }
        server->sendHeader("Location", "/?loggedout");
        server->sendHeader(
            "Set-Cookie", "BRUCESESSION=0; Path=/; Expires=Thu, 01 Jan 1970 00:00:00 GMT"
        );
        server->send(302, "text/plain", "");
    });

    // Static files
    server->on("/theme.css", HTTP_GET, []() { serveWebUIFile("theme.css", "text/css"); });
    server->on("/index.css", HTTP_GET, []() {
        serveWebUIFile("index.css", "text/css", true, index_css, index_css_size);
    });
    server->on("/index.js", HTTP_GET, []() {
        serveWebUIFile("index.js", "text/javascript", true, index_js, index_js_size);
    });

    // System Info
    server->on("/systeminfo", HTTP_GET, []() {
        if (checkUserWebAuth()) {
            char response_body[300];
            uint64_t LittleFSTotalBytes = LittleFS.totalBytes();
            uint64_t LittleFSUsedBytes = LittleFS.usedBytes();
            uint64_t SDTotalBytes = SD.totalBytes();
            uint64_t SDUsedBytes = SD.usedBytes();
            snprintf(
                response_body,
                sizeof(response_body),
                "{\"%s\":\"%s\",\"SD\":{\"%s\":\"%s\",\"%s\":\"%s\",\"%s\":\"%s\"},"
                "\"LittleFS\":{\"%s\":\"%s\",\"%s\":\"%s\",\"%s\":\"%s\"}}",
                "BRUCE_VERSION",
                BRUCE_VERSION,
                "free",
                humanReadableSize(SDTotalBytes - SDUsedBytes).c_str(),
                "used",
                humanReadableSize(SDUsedBytes).c_str(),
                "total",
                humanReadableSize(SDTotalBytes).c_str(),
                "free",
                humanReadableSize(LittleFSTotalBytes - LittleFSUsedBytes).c_str(),
                "used",
                humanReadableSize(LittleFSUsedBytes).c_str(),
                "total",
                humanReadableSize(LittleFSTotalBytes).c_str()
            );
            server->send(200, "application/json", response_body);
        }
    });

    // Get Screen
    server->on("/getscreen", HTTP_GET, []() {
        if (checkUserWebAuth()) {
            static uint8_t *screenBinBuffer = nullptr;
            static size_t screenBinBufferSize = 0;

            if (!screenBinBuffer) {
                size_t desiredSize = MAX_LOG_ENTRIES * MAX_LOG_SIZE;
                if (psramFound()) screenBinBuffer = static_cast<uint8_t *>(ps_malloc(desiredSize));
                if (!screenBinBuffer) screenBinBuffer = static_cast<uint8_t *>(malloc(desiredSize));
                if (!screenBinBuffer) {
                    server->send(503, "text/plain", "Insufficient memory for screen buffer");
                    return;
                }
                screenBinBufferSize = desiredSize;
            }

            size_t binSize = 0;
            tft.getBinLog(screenBinBuffer, binSize);
            if (binSize > screenBinBufferSize) {
                server->send(500, "text/plain", "Screen buffer overflow");
                return;
            }
            server->sendHeader("Access-Control-Allow-Origin", "*");
            server->setContentLength(binSize);
            server->send(200, "application/octet-stream", "");
            server->sendContent((const char *)screenBinBuffer, binSize);
        }
    });

    // Rename file or folder
    server->on("/rename", HTTP_POST, []() {
        if (checkUserWebAuth()) {
            if (server->hasArg("fileName") && server->hasArg("filePath")) {
                String fs = server->arg("fs");
                String fileName = server->arg("fileName");
                String filePath = server->arg("filePath");
                String filePath2 = filePath.substring(0, filePath.lastIndexOf('/') + 1) + fileName;
                // Rename the file of folder
                if (fs == "SD") {
                    if (SD.rename(filePath, filePath2))
                        server->send(200, "text/plain", filePath + " renamed to " + filePath2);
                    else server->send(200, "text/plain", "Fail renaming file.");
                } else {
                    if (LittleFS.rename(filePath, filePath2))
                        server->send(200, "text/plain", filePath + " renamed to " + filePath2);
                    else server->send(200, "text/plain", "Fail renaming file.");
                }
            }
        }
    });

    // Route to send a generic command (Tasmota compatible API)
    // https://tasmota.github.io/docs/Commands/#with-web-requests
    server->on("/cm", HTTP_POST, []() {
        if (!checkUserWebAuth()) { return; }
        if (server->hasArg("cmnd")) {
            String cmnd = server->arg("cmnd");
            if (cmnd.startsWith("nav")) {
                volatile bool *var = &SelPress;
                if (cmnd.startsWith("nav sel")) var = &SelPress;
                if (cmnd.startsWith("nav esc")) var = &EscPress;
                if (cmnd.startsWith("nav up")) var = &UpPress;
                if (cmnd.startsWith("nav down")) var = &DownPress;
                if (cmnd.startsWith("nav next")) var = &NextPress;
                if (cmnd.startsWith("nav prev")) var = &PrevPress;
                server->send(200, "text/plain", "command " + cmnd + " success");
                int time;
                if (cmnd.endsWith("0")) time = cmnd.substring(cmnd.lastIndexOf(' ')).toInt();
                else time = 10;
                auto tmp = millis() + time;
                while (tmp > millis()) {
                    AnyKeyPress = true;
                    SerialCmdPress = true;
                    *var = true;
                    if (!LongPress) vTaskDelay(pdMS_TO_TICKS(190));
                    else vTaskDelay(pdMS_TO_TICKS(50));
                }
            } else {
                if (parseSerialCommand(cmnd, false)) {
                    server->send(200, "text/plain", "command " + cmnd + " queued");
                } else {
                    server->send(400, "text/plain", "command failed, check the serial log for details");
                }
            }
        } else {
            server->send(400, "text/plain", "http request missing required arg: cmnd");
        }
    });

    // Reboot device
    server->on("/reboot", HTTP_GET, []() {
        if (checkUserWebAuth()) { ESP.restart(); }
    });

    // List files
    server->on("/listfiles", HTTP_GET, []() {
        if (checkUserWebAuth()) {
            String folder = "/";
            if (server->hasArg("folder")) { folder = server->arg("folder"); }
            if (server->arg("fs") == "SD") {
                server->send(200, "text/plain", listFiles(SD, folder));
            } else {
                server->send(200, "text/plain", listFiles(LittleFS, folder));
            }
        }
    });

    // Download, create folder and delete
    server->on("/file", HTTP_GET, []() {
        if (checkUserWebAuth()) {
            if (server->hasArg("name") && server->hasArg("action")) {
                String fileName = server->arg("name");
                String fileAction = server->arg("action");
                String fileSys = server->arg("fs");
                bool useSD = false;
                if (fileSys == "SD") useSD = true;

                FS *fs;
                if (useSD) {
                    fs = &SD;
                } else fs = &LittleFS;

                log_i("filename: %s\n", fileName.c_str());
                log_i("fileAction: %s\n", fileAction.c_str());

                if (!fs->exists(fileName)) {
                    if (fileAction == "create") {
                        if (fs->mkdir(fileName)) {
                            server->send(200, "text/plain", "Created new folder: " + String(fileName));
                        } else {
                            server->send(200, "text/plain", "FAIL creating folder: " + String(fileName));
                        }
                    } else if (fileAction == "createfile") {
                        File newFile = fs->open(fileName, FILE_WRITE, true);
                        if (newFile) {
                            newFile.close();
                            server->send(200, "text/plain", "Created new file: " + String(fileName));
                        } else {
                            server->send(200, "text/plain", "FAIL creating file: " + String(fileName));
                        }
                    } else server->send(400, "text/plain", "ERROR: file does not exist");

                } else {
                    if (fileAction == "download") {
                        File f = fs->open(fileName, FILE_READ);
                        if (f) {
                            String base = fileName.substring(fileName.lastIndexOf('/') + 1);
                            server->sendHeader(
                                "Content-Disposition", "attachment; filename=\"" + base + "\""
                            );
                            server->streamFile(f, "application/octet-stream");
                            f.close();
                        } else {
                            server->send(500, "text/plain", "Failed to open file for reading");
                        }
                    } else if (fileAction == "image") {
                        String extension = fileName.substring(fileName.lastIndexOf('.') + 1);
                        // https://www.iana.org/assignments/media-types/media-types.xhtml#image
                        if (extension == "jpg") extension = "jpeg"; // www.rfc-editor.org/rfc/rfc2046.html
                        File f = fs->open(fileName, FILE_READ);
                        if (f) {
                            server->streamFile(f, "image/" + extension);
                            f.close();
                        } else {
                            server->send(500, "text/plain", "Failed to open file for reading");
                        }
                    } else if (fileAction == "delete") {
                        if (deleteFromSd(*fs, fileName)) {
                            server->send(200, "text/plain", "Deleted : " + String(fileName));
                        } else {
                            server->send(200, "text/plain", "FAIL deleting: " + String(fileName));
                        }
                    } else if (fileAction == "create") {
                        if (fs->mkdir(fileName)) {
                            server->send(200, "text/plain", "Created new folder: " + String(fileName));
                        } else {
                            server->send(200, "text/plain", "FAIL creating folder: " + String(fileName));
                        }
                    } else if (fileAction == "createfile") {
                        File newFile = fs->open(fileName, FILE_WRITE, true);
                        if (newFile) {
                            newFile.close();
                            server->send(200, "text/plain", "Created new file: " + String(fileName));
                        } else {
                            server->send(200, "text/plain", "FAIL creating file: " + String(fileName));
                        }

                    } else if (fileAction == "edit") {
                        File editFile = fs->open(fileName, FILE_READ);
                        if (editFile) {
                            String fileContent = editFile.readString();
                            server->send(200, "text/plain", fileContent);
                            editFile.close();
                        } else {
                            server->send(500, "text/plain", "Failed to open file for reading");
                        }

                    } else {
                        server->send(400, "text/plain", "ERROR: invalid action param supplied");
                    }
                }
            } else {
                server->send(400, "text/plain", "ERROR: name and action params required");
            }
        }
    });

    // Edit file
    server->on("/edit", HTTP_POST, []() {
        if (checkUserWebAuth()) {
            if (server->hasArg("name") && server->hasArg("content") && server->hasArg("fs")) {
                String fileName = server->arg("name");
                String fileContent = server->arg("content");
                bool useSD = false;

                if (server->arg("fs") == "SD") { useSD = true; }

                fs::FS *fs = useSD ? (fs::FS *)&SD : (fs::FS *)&LittleFS;
                String fsType = useSD ? "SD" : "LittleFS";

                if (useSD) {              // LittleFS is already mounted
                    if (!setupSdCard()) { // only tries to mount SD if editting on SD
                        server->send(500, "text/plain", "Failed to initialize file system: " + fsType);
                        return;
                    }
                }

                File editFile = fs->open(fileName, FILE_WRITE);
                if (editFile) {
                    if (editFile.write((const uint8_t *)fileContent.c_str(), fileContent.length())) {
                        server->send(200, "text/plain", "File edited: " + fileName);
                    } else {
                        server->send(500, "text/plain", "Failed to write to file: " + fileName);
                    }
                    editFile.close();
                } else {
                    server->send(500, "text/plain", "Failed to open file for writing: " + fileName);
                }

            } else {
                server->send(400, "text/plain", "ERROR: name, content, and fs parameters required");
            }
        }
    });

    server->on("/video.js", HTTP_GET, []() { serveWebUIFile("video.js", "text/javascript", true, video_js, video_js_size); });
    server->on(
        "/upraw",
        HTTP_POST,
        []() { if (rawAuth) server->send(rawOk ? 200 : 500, "text/plain", rawOk ? "ok" : "Karte voll, fehlt oder Name nicht erlaubt"); },
        handleRawUpload
    );

    // File upload
    server->on(
        "/upload",
        HTTP_POST,
        []() { server->send(200, "text/plain", "File upload completed"); },
        handleUpload
    );

    // Wi-Fi configuration
    server->on("/wifi", HTTP_GET, []() {
        if (checkUserWebAuth()) {
            if (server->hasArg("usr") && server->hasArg("pwd")) {
                String usr = server->arg("usr");
                String pwd = server->arg("pwd");
                bruceConfig.setWebUICreds(usr.c_str(), pwd.c_str());
                server->send(200, "text/plain", "User: " + usr + " configured with password: " + pwd);
            }
        }
    });

    server->begin();

    // Weg 2: Pump-Task starten, die den synchronen Server bedient (handleClient()).
    webUiPumpRun = true;
    if (!webUiPumpTask) {
        xTaskCreatePinnedToCore(webUiPumpLoop, "webuiPump", 8192, nullptr, 1, &webUiPumpTask, 1);
    }

    bool httpOk = server->isListening();
    Serial.printf(
        "Webserver %s heap=%u\n", httpOk ? "LISTEN" : "FAILED",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL)
    );
}

/**********************************************************************
**  Function: startWebUi
**  Start the WebUI
**********************************************************************/
void startWebUi(bool mode_ap) {
    bool keepWifiConnected = false;
    if (!WiFi.isConnected()) {
        if (mode_ap) wifiConnectMenu(WIFI_AP);
        else wifiConnectMenu(WIFI_STA);
    } else {
        keepWifiConnected = true;
    }

    // configure web server

    if (!server) {
        // Clear this vector to free stack memory
        options.clear();

        Serial.println("Configuring Webserver ...");
        if (psramFound()) server = (WebUiServer *)ps_malloc(sizeof(WebUiServer));
        else server = (WebUiServer *)malloc(sizeof(WebUiServer));

        new (server) WebUiServer(default_webserverporthttp);

        configureWebServer();

        isWebUIActive = true;
    }
    tft.setLogging();
    drawWebUiScreen(mode_ap);

    while (!check(EscPress)) {
        // nothing here, just to hold the screen until the server is on.
        vTaskDelay(pdMS_TO_TICKS(70));
    }

    bool closeServer = false;

    options.clear();
    options.emplace_back("Run in background", []() {});
    options.emplace_back("Exit", [&closeServer]() { closeServer = true; });

    loopOptions(options);

    if (closeServer) {
        stopWebUi();
        vTaskDelay(pdMS_TO_TICKS(100));
        if (!keepWifiConnected) { wifiDisconnect(); }
    }
}
