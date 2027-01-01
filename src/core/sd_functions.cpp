#include "sd_functions.h"
#include "bus_HAL.h"
#include "display.h" // using displayRedStripe as error msg
#include "modules/badusb_ble/ducky_typer.h"
#include "modules/bjs_interpreter/interpreter.h"
#include "modules/gps/wdgwars.h"
#include "modules/gps/wigle.h"
#include "modules/ir/TV-B-Gone.h"
#include "modules/ir/custom_ir.h"
#include "modules/others/audio.h"
#if defined(HAS_SPEAKER)
#include "modules/others/audio_player.h"
#endif
#include "modules/others/qrcode_menu.h"
#include "modules/rf/rf_send.h"
#include "mykeyboard.h" // using keyboard when calling rename
#include "passwords.h"
#include "scrollableTextArea.h"
#include <globals.h>

#include <MD5Builder.h>
#include <algorithm> // for std::sort
#include <Preferences.h>
#include <esp_rom_crc.h>

// SPIClass sdcardSPI;
String fileToCopy;
std::vector<FileList> fileList;

/***************************************************************************************
** Function name: setupLittleFS
** Description:   Start LittleFS
***************************************************************************************/
bool setupLittleFS(uint8_t maxFiles) {
    if (maxFiles < 1) { maxFiles = 1; }
    return LittleFS.begin(false, "/littlefs", maxFiles);
}

/***************************************************************************************
** Function name: closeLittleFS
** Description:   Turn Off LittleFS, set littlefsMounted state to false
***************************************************************************************/
void closeLittleFS() {
    LittleFS.end();
    Serial.println("LittleFS Unmounted...");
}

/***************************************************************************************
** Function name: setupSdCard
** Description:   Start SD Card
***************************************************************************************/
uint32_t ultraSdHz = 20000000UL; // eigen 23.12.2026 Video Stufe 1: 20 MHz (gemessen 1448 kB/s statt 427 bei 4 MHz, CRC = PC)
bool setupSdCard(uint8_t maxFiles) {
    if (maxFiles < 1) { maxFiles = 1; }
#ifndef USE_SD_MMC
    if (bruceConfigPins.SDCARD_bus.sck < 0) {
        sdcardMounted = false;
        return false;
    }
#endif
    // avoid unnecessary remounting
    if (sdcardMounted) return true;
    bool result = true;
#ifdef USE_SD_MMC
    if (!SD.begin("/sdcard", true, false, BOARD_MAX_SDMMC_FREQ, maxFiles)) {
        sdcardMounted = false;
        result = false;
    }
#else
    {
        // acquireSPIBus() never begin()s the display's bus (it's already running), so a non-null,
        // non-sdcardSPI result means these pins are physically the display's own bus. Reusing the
        // pointer it returns (instead of calling tft.getSPIinstance() here) also keeps this file
        // buildable on boards with a non-SPI (e.g. parallel) display, where that accessor doesn't
        // exist at all.
        SPIClass *bus = acquireSPIBus(
            bruceConfigPins.SDCARD_bus.sck, bruceConfigPins.SDCARD_bus.miso, bruceConfigPins.SDCARD_bus.mosi
        );
        if (bus != nullptr && bus != &sdcardSPI) {
            Serial.println("SDCard in the same Bus as TFT, using TFT SPI instance");
            if (!SD.begin(bruceConfigPins.SDCARD_bus.cs, *bus, ultraSdHz, "/sd", maxFiles)) {
                result = false;
                Serial.println("SDCard in the same Bus as TFT, but failed to mount");
            }
        } else {
            // SDCard on a dedicated bus: it's the anchor/owner of sdcardSPI, so start it here.
            if (!sdcardSPI.begin(
                    (int8_t)bruceConfigPins.SDCARD_bus.sck,
                    (int8_t)bruceConfigPins.SDCARD_bus.miso,
                    (int8_t)bruceConfigPins.SDCARD_bus.mosi,
                    (int8_t)bruceConfigPins.SDCARD_bus.cs
                )) {
                Serial.println("Failed starting SPI Bus");
            } // start SPI communications
            delay(20);
            bool mounted = SD.begin((int8_t)bruceConfigPins.SDCARD_bus.cs, sdcardSPI, ultraSdHz, "/sd", maxFiles);
            if (!mounted && ultraSdHz > 4000000UL) { // eigen 23.12.2026: card does not like 20 MHz -> Bruce default
                Serial.printf("SDCard failed at %u Hz, retry 4 MHz\n", (unsigned)ultraSdHz);
                SD.end();
                mounted = SD.begin((int8_t)bruceConfigPins.SDCARD_bus.cs, sdcardSPI, 4000000UL, "/sd", maxFiles);
                if (mounted) ultraSdHz = 4000000UL;
            }
            if (!mounted) {
                result = false;
                Serial.println("SDCard in a different Bus, sdcardSPI failed to mount");
#if defined(ARDUINO_M5STICK_C_PLUS) || defined(ARDUINO_M5STICK_C_PLUS2)
                // If using Shared SPI, do not stop the bus if SDCard is not present
                // If using Legacy, release the pins from this SPI Bus
                if (bruceConfigPins.SDCARD_bus.miso != bruceConfigPins.CC1101_bus.miso) sdcardSPI.end();
#endif
            }
            Serial.println("SDCard in a different Bus, using sdcardSPI instance");
        }
    }
#endif

    if (result == false) {
        Serial.println("SDCARD NOT mounted, check wiring and format");
        Serial.printf(
            "Pins: SCK=%d, MISO=%d, MOSI=%d, CS=%d\n",
            bruceConfigPins.SDCARD_bus.sck,
            bruceConfigPins.SDCARD_bus.miso,
            bruceConfigPins.SDCARD_bus.mosi,
            bruceConfigPins.SDCARD_bus.cs
        );
        sdcardMounted = false;
        return false;
    } else {
        Serial.println("SDCARD mounted successfully");
        sdcardMounted = true;
        return true;
    }
}

/***************************************************************************************
** Function name: closeSdCard
** Description:   Turn Off SDCard, set sdcardMounted state to false
***************************************************************************************/
void closeSdCard() {
    SD.end();
    Serial.println("SD Card Unmounted...");
    sdcardMounted = false;
}

/***************************************************************************************
** Function name: ToggleSDCard
** Description:   Turn Off or On the SDCard, return sdcardMounted state
***************************************************************************************/
bool ToggleSDCard() {
    if (sdcardMounted == true) {
        closeSdCard();
        sdcardMounted = false;
        return false;
    } else {
        sdcardMounted = setupSdCard();
        return sdcardMounted;
    }
}
/***************************************************************************************
** Function name: deleteFromSd
** Description:   delete file or folder
***************************************************************************************/
bool deleteFromSd(FS fs, String path) {
    File dir = fs.open(path);
    Serial.printf("Deleting: %s\n", path.c_str());
    if (!dir.isDirectory()) {
        dir.close();
        return fs.remove(path.c_str());
    }

    dir.rewindDirectory();
    bool success = true;

    bool isDir;
    String fileName = dir.getNextFileName(&isDir);
    while (fileName != "") {
        if (isDir) {
            success &= deleteFromSd(fs, fileName);
        } else {
            success &= fs.remove(fileName.c_str());
        }
        fileName = dir.getNextFileName(&isDir);
    }

    dir.close();
    // Apaga a própria pasta depois de apagar seu conteúdo
    success &= fs.rmdir(path.c_str());
    return success;
}

/***************************************************************************************
** Function name: renameFile
** Description:   rename file or folder
***************************************************************************************/
bool renameFile(FS fs, String path, String filename) {
    String newName = keyboard(filename, 76, "Type the new Name:");
    if (newName == "\x1B") return false;
    // Rename the file of folder
    if (fs.rename(path, path.substring(0, path.lastIndexOf('/')) + "/" + newName)) {
        // Serial.println("Renamed from " + filename + " to " + newName);
        return true;
    } else {
        // Serial.println("Fail on rename.");
        return false;
    }
}
/***************************************************************************************
** Function name: copyToFs
** Description:   copy file from SD or LittleFS to LittleFS or SD
***************************************************************************************/
bool copyToFs(FS from, FS to, String path, bool draw) {
    // Using Global Buffer
    bool result = false;
    if (!sdcardMounted) {
        if (!setupSdCard()) {
            sdcardMounted = false;
            Serial.println("SD Card not mounted");
            return false;
        }
    }
    /*
    begin(bool formatOnFail = false, const char *basePath = "/littlefs", uint8_t maxOpenFiles = (uint8_t)10U,
    const char *partitionLabel = "spiffs")
    */
    if (!setupLittleFS()) {
        Serial.println("LittleFS not mounted");
        return false;
    }

    File source = from.open(path, FILE_READ);
    if (!source) {
        Serial.println("Fail opening Source file");
        return false;
    }
    path = path.substring(path.lastIndexOf('/'));
    if (!path.startsWith("/")) path = "/" + path;
    File dest = to.open(path, FILE_WRITE);
    if (!dest) {
        Serial.println("Fail creating destination file");
        return false;
    }
    size_t bytesRead;
    int tot = source.size();
    int prog = 0;

    if (&to == &LittleFS && (LittleFS.totalBytes() - LittleFS.usedBytes()) < tot) {
        displayError("Not enought space", true);
        return false;
    }
    const int bufSize = 1024;
    // heap-allocated (not stack) to keep this buffer off the task stack; freed before
    // every return below
    uint8_t *buff = (uint8_t *)malloc(bufSize);
    // tft.drawRect(5,tftHeight-12, (tftWidth-10), 9, bruceConfig.priColor);
    while ((bytesRead = source.read(buff, bufSize)) > 0) {
        if (dest.write(buff, bytesRead) != bytesRead) {
            // Serial.println("Falha ao escrever no arquivo de destino");
            source.close();
            dest.close();
            Serial.println("Error 5");
            free(buff);
            return false;
        } else {
            prog += bytesRead;
            float rad = 360 * prog / tot;
            if (draw)
                tft.drawArc(
                    tftWidth / 2,
                    tftHeight / 2,
                    tftHeight / 4,
                    tftHeight / 5,
                    0,
                    int(rad),
                    ALCOLOR,
                    bruceConfig.bgColor,
                    true
                );
        }
    }
    if (prog == tot) result = true;
    else {
        displayError("Fail Copying File", true);
        free(buff);
        return false;
    }

    free(buff);
    return result;
}

/***************************************************************************************
** Function name: copyFile
** Description:   copy file address to memory
***************************************************************************************/
bool copyFile(FS fs, String path) {
    File file = fs.open(path, FILE_READ);
    if (!file.isDirectory()) {
        fileToCopy = path;
        file.close();
        return true;
    } else {
        displayRedStripe("Cannot copy Folder");
        file.close();
        return false;
    }
}

/***************************************************************************************
** Function name: pasteFile
** Description:   paste file to new folder
***************************************************************************************/
bool pasteFile(FS fs, String path) {
    // Using Global Buffer

    // Abrir o arquivo original
    File sourceFile = fs.open(fileToCopy, FILE_READ);
    if (!sourceFile) {
        // Serial.println("Falha ao abrir o arquivo original para leitura");
        return false;
    }

    // Criar o arquivo de destino
    File destFile = fs.open(path + "/" + fileToCopy.substring(fileToCopy.lastIndexOf('/') + 1), FILE_WRITE);
    if (!destFile) {
        // Serial.println("Falha ao criar o arquivo de destino");
        sourceFile.close();
        return false;
    }

    // Ler dados do arquivo original e escrever no arquivo de destino
    size_t bytesRead;
    int tot = sourceFile.size();
    int prog = 0;
    const int bufSize = 1024;
    uint8_t buff[1024] = {0};
    // tft.drawRect(5,tftHeight-12, (tftWidth-10), 9, bruceConfig.priColor);
    while ((bytesRead = sourceFile.read(buff, bufSize)) > 0) {
        if (destFile.write(buff, bytesRead) != bytesRead) {
            // Serial.println("Falha ao escrever no arquivo de destino");
            sourceFile.close();
            destFile.close();
            return false;
        } else {
            prog += bytesRead;
            float rad = 360 * prog / tot;
            tft.drawArc(
                tftWidth / 2,
                tftHeight / 2,
                tftHeight / 4,
                tftHeight / 5,
                0,
                int(rad),
                ALCOLOR,
                bruceConfig.bgColor,
                true
            );
            // tft.fillRect(7,tftHeight-10, (tftWidth-14)*prog/tot, 5, bruceConfig.priColor);
        }
    }

    // Fechar ambos os arquivos
    sourceFile.close();
    destFile.close();
    return true;
}

/***************************************************************************************
** Function name: createFolder
** Description:   create new folder
***************************************************************************************/
bool createFolder(FS fs, String path) {
#if __has_include(<ultra_ui.h>)
    String foldername = keyboard("", 76, "Ordnername:");
    foldername.trim();
    if (foldername == "\x1B" || !foldername.length() || returnToMenu) return false;
    if (foldername.indexOf('/') >= 0) { displayError("Kein / im Namen", true); return false; }
    if (!fs.mkdir(path + (path.endsWith("/") ? "" : "/") + foldername)) {
        displayError("Ordner nicht angelegt", true);
        return false;
    }
    return true;
#else
    String foldername = keyboard("", 76, "Folder Name: ");
    if (foldername == "\x1B") return false;
    if (!fs.mkdir(path + "/" + foldername)) {
        displayRedStripe("Couldn't create folder");
        return false;
    }
    return true;
#endif
}

/**********************************************************************
**  Function: readLineFromFile
**  Read the line of the config file until the ';'
**********************************************************************/
String readLineFromFile(File myFile) {
    String line = "";
    char character;

    while (myFile.available()) {
        character = myFile.read();
        if (character == ';') { break; }
        line += character;
    }
    return line;
}

/***************************************************************************************
** Function name: folderExists
** Description:   check if a folder exists
***************************************************************************************/
bool folderExists(FS fs, String path) {
    if (path == "" || path == "/") return true;

    File dir = fs.open(path);
    if (!dir) return false;

    bool isDir = dir.isDirectory();
    dir.close();
    return isDir;
}

/***************************************************************************************
** Function name: readSmallFile
** Description:   read a small (<3KB) file and return its contents as a single string
**                on any error returns an empty string
***************************************************************************************/
String readSmallFile(FS &fs, const String &filepath) {
    String fileContent = "";
    File file;

    file = fs.open(filepath, FILE_READ);
    if (!file) return "";

    size_t fileSize = file.size();
    if (fileSize > SAFE_STACK_BUFFER_SIZE || fileSize > ESP.getFreeHeap()) {
        displayError("File is too big", true);
        return "";
    }
    // TODO: if(psramFound()) -> use PSRAM instead

    fileContent = file.readString();

    file.close();
    return fileContent;
}

/***************************************************************************************
** Function name: readFile
** Description:   read file and return its contents as a char*
**                caller needs to call free()
***************************************************************************************/
char *readBigFile(FS *fs, const String &filepath, bool binary, size_t *fileSize) {
    File file = fs->open(filepath);
    if (!file) {
        Serial.printf("Could not open file: %s\n", filepath.c_str());
        return NULL;
    }

    size_t fileLen = file.size();
    char *buf = (char *)(psramFound() ? ps_malloc(fileLen + 1) : malloc(fileLen + 1));
    if (fileSize != NULL) { *fileSize = file.size(); }

    if (!buf) {
        Serial.printf("Could not allocate memory for file: %s\n", filepath.c_str());
        return NULL;
    }

    size_t bytesRead = 0;
    while (bytesRead < fileLen && file.available()) {
        size_t toRead = fileLen - bytesRead;
        if (toRead > 512) { toRead = 512; }
        file.read((uint8_t *)(buf + bytesRead), toRead);
        bytesRead += toRead;
    }
    buf[bytesRead] = '\0';
    file.close();

    return buf;
}

/***************************************************************************************
** Function name: getFileSize
** Description:   get a file size without opening
***************************************************************************************/
size_t getFileSize(FS &fs, String filepath) {
    File file = fs.open(filepath, FILE_READ);
    if (!file) return 0;
    size_t fileSize = file.size();
    file.close();
    return fileSize;
}

String md5File(FS &fs, const String &filepath) {
    if (!fs.exists(filepath)) return "";
    File file = fs.open(filepath, FILE_READ);
    if (!file) return "";
    if (file.isDirectory()) {
        file.close();
        return "";
    }
    // Block-wise: any file size, binary safe, never waits for a key press.
    MD5Builder md5;
    md5.begin();
    uint8_t buf[512];
    size_t n;
    while ((n = file.read(buf, sizeof(buf))) > 0) md5.add(buf, n);
    file.close();
    md5.calculate();
    return (md5.toString());
}

String crc32File(FS &fs, const String &filepath) {
    if (!fs.exists(filepath)) return "";
    File file = fs.open(filepath, FILE_READ);
    if (!file) return "";
    if (file.isDirectory()) {
        file.close();
        return "";
    }
    // derived from
    // https://techoverflow.net/2022/08/05/how-to-compute-crc32-with-ethernet-polynomial-0x04c11db7-on-esp32-crc-h/
    // esp_rom_crc32_le() chains like zlib's crc32(), so the file is read block-wise.
    uint32_t romCRC = 0;
    uint8_t buf[512];
    size_t n;
    while ((n = file.read(buf, sizeof(buf))) > 0) romCRC = esp_rom_crc32_le(romCRC, buf, n);
    file.close();

    char s[18] = {0};
    snprintf(s, sizeof(s), "%08lX\n", (unsigned long)romCRC);
    return (String(s));
}

/***************************************************************************************
** Function name: sortList
** Description:   sort files/folders by name
***************************************************************************************/
bool sortList(const FileList &a, const FileList &b) {
    if (a.folder != b.folder) {
        return a.folder > b.folder; // true if a is a folder and b is not
    }
    // Order items alphabetically
    String fa = a.filename.c_str();
    fa.toUpperCase();
    String fb = b.filename.c_str();
    fb.toUpperCase();
    return fa < fb;
}

/***************************************************************************************
** Function name: checkExt
** Description:   check file extension
***************************************************************************************/
bool checkExt(String ext, String pattern) {
    ext.toUpperCase();
    pattern.toUpperCase();
    if (ext == pattern) return true;

    // If the pattern is a list of extensions (e.g., "TXT|JPG|PNG"), split and check
    int start = 0;
    int end = pattern.indexOf('|');
    while (end != -1) {
        String currentExt = pattern.substring(start, end);
        if (ext == currentExt) { return true; }
        start = end + 1;
        end = pattern.indexOf('|', start);
    }

    // Check the last extension in the list
    String lastExt = pattern.substring(start);
    return ext == lastExt;
}

/***************************************************************************************
** Function name: readFs
** Description:   read files/folders from a folder
***************************************************************************************/
void readFs(FS &fs, const String &folder, const String &allowed_ext) {
    int allFilesCount = 0;
    fileList.clear();
    FileList object;

    File root = fs.open(folder);
    if (!root || !root.isDirectory()) { return; }

    while (true) {
        bool isDir;
        String fullPath = root.getNextFileName(&isDir);
        String nameOnly = fullPath.substring(fullPath.lastIndexOf("/") + 1);
        if (fullPath == "") { break; }
        // Serial.printf("Path: %s (isDir: %d)\n", fullPath.c_str(), isDir);

        if (isDir) {
            object.filename = nameOnly;
            object.folder = true;
            object.operation = false;
            fileList.push_back(object);
        } else {
            int dotIndex = nameOnly.lastIndexOf(".");
            String ext = dotIndex >= 0 ? nameOnly.substring(dotIndex + 1) : "";
            if (allowed_ext == "*" || checkExt(ext, allowed_ext)) {
                object.filename = nameOnly;
                object.folder = false;
                object.operation = false;
                fileList.push_back(object);
            }
        }
    }
    root.close();

    // Sort folders/files
    std::sort(fileList.begin(), fileList.end(), sortList);

    Serial.println("Files listed with: " + String(fileList.size()) + " files/folders found");

    // Adds Operational btn at the botton
    object.filename = "> Back";
    object.folder = false;
    object.operation = true;

    fileList.push_back(object);
}

/*********************************************************************
**  Function: loopSD
**  Where you choose what to do with your SD Files
**********************************************************************/
#if __has_include(<ultra_ui.h>)
extern volatile uint32_t ultraTapSeq, ultraHeldTapSeq;
bool ultraIsPicture(const String &name);           // ultra_viewer.inc
int ultraViewImage(FS &fs, std::vector<String> &paths, int &idx); // 0 closed, 1 used; swipe = next/prev
// 23.12.2026 user: «nicht abspielbare Dateien direkt aus der Liste löschen … lang drücken zeigt Infos,
// Umbenennen, Kopieren, Verschieben und Löschen».
// 23.12.2026 user: «verschieben … die Ordneransichten sieht … Root und SD-Karte getrennt» + HTML per Klick
// nach PortalTemplates/Hauptordner. Kopieren/Verschieben öffnet eine Zielliste: Vorschläge je Dateityp,
// dann «SD-Karte» / «Intern (Uhr)» mit Ordnerauswahl («Hierher»). Ausfall: Fehler beim Kopieren -> halbe
// Kopie wird gelöscht, Original bleibt; gleicher Name im Ziel -> «Name (2).ext» statt Überschreiben;
// Zielordner fehlt -> wird angelegt; keine SD -> Meldung, nichts passiert.
static String ultraJoin(const String &folder, const String &name) { return folder + (folder.endsWith("/") ? "" : "/") + name; }
static String ultraFreeName(FS &fs, const String &folder, const String &name) {
    if (!fs.exists(ultraJoin(folder, name))) return ultraJoin(folder, name);
    const int dot = name.lastIndexOf('.');
    const String stem = dot > 0 ? name.substring(0, dot) : name, ext = dot > 0 ? name.substring(dot) : String();
    for (int i = 2; i < 1000; ++i) {
        const String p = ultraJoin(folder, stem + " (" + String(i) + ")" + ext);
        if (!fs.exists(p)) return p;
    }
    return String();
}
#include "ultra_recent.inc"
bool watchRenameFile(FS &fs, const String &path, String *newName = nullptr) {
    const String name = path.substring(path.lastIndexOf('/') + 1), folder = path.substring(0, path.lastIndexOf('/'));
    String neu = keyboard(name, 76, "Neuer Name:");
    neu.trim();
    if (neu == "\x1B" || !neu.length() || neu == name || returnToMenu) return false;
    if (neu.indexOf('/') >= 0) { displayError("Kein / im Namen", true); return false; }
    const String to = ultraJoin(folder.length() ? folder : String("/"), neu);
    if (fs.exists(to)) { displayError("Name schon vorhanden", true); return false; }
    if (!fs.rename(path, to)) { displayError("Umbenennen fehlgeschlagen", true); return false; }
    ultraRefMoved(fs, path, fs, to);
    if (newName) *newName = neu; // the list selects the renamed entry
    displaySuccess("Umbenannt", true);
    return true;
}
static String ultraParent(const String &p) {
    const int s = p.lastIndexOf('/');
    return s <= 0 ? String("/") : p.substring(0, s);
}
static bool ultraMkdirs(FS &fs, const String &folder) {
    if (folder == "/" || fs.exists(folder)) return true;
    if (!ultraMkdirs(fs, ultraParent(folder))) return false;
    return fs.mkdir(folder);
}
String ultraMovedTo;   // S19: last move target, so favourites follow a moved file
bool ultraTransfer(FS &src, const String &path, FS &fs, const String &folder, bool move) {
    const String name = path.substring(path.lastIndexOf('/') + 1);
    if (move && &src == &fs && ultraParent(path) == folder) { displayInfo("Liegt schon dort", true); return false; }
    File in = src.open(path, FILE_READ);
    if (!in || in.isDirectory()) { if (in) in.close(); displayError("Datei fehlt", true); return false; }
    if (!ultraMkdirs(fs, folder)) { in.close(); displayError("Ordner nicht anlegbar", true); return false; }
    const String to = ultraFreeName(fs, folder, name);
    if (!to.length()) { in.close(); displayError("Kein freier Name", true); return false; }
    Serial.printf("[Move] %s %s -> %s %s\n", move ? "move" : "copy", path.c_str(), &fs == &SD ? "SD" : "int", to.c_str());
    if (move && &src == &fs) { // same storage: just a new directory entry, no copying
        in.close();
        if (!fs.rename(path, to)) { displayError("Verschieben fehlgeschlagen", true); return false; }
        if (&fs == &SD) ultraMovedTo = to;
        ultraRefMoved(src, path, fs, to);
        displaySuccess("Verschoben nach " + folder, true);
        return true;
    }
    File out = fs.open(to, FILE_WRITE);
    if (!out) { in.close(); displayError("Ziel nicht schreibbar", true); return false; }
    const size_t total = in.size();
    const size_t bufN = 8192;
    uint8_t *buf = (uint8_t *)malloc(bufN);
    bool ok = buf != nullptr, cancel = false;
    size_t done = 0;
    uint32_t shown = 0;
    while (ok && done < total) {
        const size_t n = in.read(buf, bufN);
        if (!n || out.write(buf, n) != n) { ok = false; break; }
        done += n;
        if (millis() - shown > 250) { shown = millis(); progressHandler((int)done, total, "Kopiere"); }
        if (check(EscPress)) { cancel = true; ok = false; }
    }
    free(buf);
    in.close();
    out.close();
    if (!ok) {
        fs.remove(to); // never leave half a file
        displayError(cancel ? "Abgebrochen" : "Kopieren fehlgeschlagen", true);
        return false;
    }
    if (move && &fs == &SD) ultraMovedTo = to;
    if (move) ultraRefMoved(src, path, fs, to);
    if (move && !src.remove(path)) displayError("Kopiert, Original nicht gelöscht", true);
    else displaySuccess((move ? "Verschoben nach " : "Kopiert nach ") + folder, true);
    return true;
}
// Folder picker: «Hierher», subfolders, «Zurück» (one level up, at the root back to the target list).
// Back selects the folder we came from (zurueck-navigation).
static bool ultraPickFolder(FS &fs, const char *label, String &folder) {
    String cur = "/", select;
    for (;;) {
        if (returnToMenu) return false;
        std::vector<String> dirs;
        File d = fs.open(cur);
        if (d && d.isDirectory()) {
            for (File f = d.openNextFile(); f; f = d.openNextFile()) {
                if (f.isDirectory()) {
                    String n = f.name();
                    n = n.substring(n.lastIndexOf('/') + 1);
                    if (n.length() && !n.startsWith(".") && n != "System Volume Information") dirs.push_back(n);
                }
                f.close();
                if (dirs.size() >= 200) break; // RAM guard
            }
        }
        if (d) d.close();
        std::sort(dirs.begin(), dirs.end(), [](const String &x, const String &y) {
            return strcasecmp(x.c_str(), y.c_str()) < 0;
        });
        std::vector<Option> o;
        o.push_back({"Hierher", []() {}});
        int sel = 0;
        for (size_t i = 0; i < dirs.size(); ++i) {
            o.push_back({dirs[i] + "/", []() {}});
            if (dirs[i] == select) sel = (int)i + 1;
        }
        o.push_back({"Zurück", []() {}});
        const String title = String(label) + ": " + cur;
        const int a = loopOptions(o, MENU_TYPE_REGULAR, title.c_str(), sel);
        if (returnToMenu) return false;
        if (a == 0) { folder = cur; return true; }
        if (a >= 1 && a <= (int)dirs.size()) { cur = ultraJoin(cur, dirs[a - 1]); select = ""; continue; }
        if (cur == "/") return false;
        select = cur.substring(cur.lastIndexOf('/') + 1);
        cur = ultraParent(cur);
    }
}
void watchMoveCopy(FS &fs, const String &path, bool move) {
    struct Target { String label; FS *fs; String folder; };
    std::vector<Target> sug;
    String n = path;
    n.toLowerCase();
    if (n.endsWith(".html") || n.endsWith(".htm")) {
        sug.push_back({"PortalTemplates", &fs, "/PortalTemplates"});
        sug.push_back({"Hauptordner", &fs, "/"});
    } else if (ultraIsPicture(n)) sug.push_back({"Medien/Bilder", &SD, "/Medien/Bilder"});
    else if (n.endsWith(".avi") || n.endsWith(".mjpeg") || n.endsWith(".mjpg") || n.endsWith(".mp4"))
        sug.push_back({"Medien/Videos", &SD, "/Medien/Videos"});
    if (move) { // already there -> no suggestion
        const String here = ultraParent(path);
        for (size_t i = sug.size(); i-- > 0;)
            if (sug[i].fs == &fs && sug[i].folder == here) sug.erase(sug.begin() + i);
    }
    int sel = 0;
    for (;;) {
        std::vector<Option> o;
        for (auto &t : sug) o.push_back({t.label, []() {}});
        const int sdAt = o.size();
        o.push_back({"SD-Karte", []() {}});
        o.push_back({"Intern (Uhr)", []() {}});
        o.push_back({"Zurück", []() {}});
        const int a = loopOptions(o, MENU_TYPE_REGULAR, move ? "Verschieben nach" : "Kopieren nach", sel);
        if (returnToMenu || a < 0) return;
        sel = a;
        FS *dst = nullptr;
        String folder;
        if (a < sdAt) { dst = sug[a].fs; folder = sug[a].folder; }
        else if (a == sdAt || a == sdAt + 1) {
            dst = a == sdAt ? (FS *)&SD : (FS *)&LittleFS;
            if (dst == &SD && !sdcardMounted) { displayError("Keine SD-Karte", true); continue; }
            if (!ultraPickFolder(*dst, a == sdAt ? "SD" : "Intern", folder)) continue; // back -> target list
        } else return;
        if (dst == &SD && !sdcardMounted) { displayError("Keine SD-Karte", true); continue; }
        ultraTransfer(fs, path, *dst, folder, move);
        return;
    }
}
bool watchDeleteFile(FS &fs,const String &path) {  // also used by the picture viewer
    const String title="Datei löschen?";
    std::vector<Option> choices={{"Nein", [](){}},{"Ja, löschen", [](){}},{path.substring(path.lastIndexOf('/')+1),[](){}}};
    choices.back().enabled=false;
    if(loopOptions(choices,MENU_TYPE_REGULAR,title.c_str())!=1 || returnToMenu)return false;
    // Only remove a single file. Never recurse if the entry changed.
    File f=fs.open(path,FILE_READ);
    if(!f || f.isDirectory()){displayError("Datei fehlt",true);return false;}
    f.close();
    if(!fs.remove(path)){displayError("Löschen fehlgeschlagen",true);return false;}
    displaySuccess("Gelöscht",true);
    return true;
}
// 24.12.2026 (N6, user: «kompliziert … in den Dateien zu senden»): ein Tipp oeffnet die Datei direkt
// (Bild, Video, .sub -> Senden, Text, Ton), lang druecken oder unbekannte Art zeigt EIN kurzes Menue.
// S13 (Codex S12 §6): gleiche sechs Plätze für jede Datei, Dateispezifisches und Seltenes unter «Mehr». Ausfall: Datei fehlt/kaputt -> Meldung des jeweiligen Betrachters.
bool ultraVideoPlay(const String &path); // ultra_video.inc
bool ultraStopping();
int ultraTiles(const String &title, const std::vector<const char *> &labels, int focus, bool hold); // ultra_sheet.inc
void ultraTextView(FS &fs, const String &path);
void ultraInfoView(FS &fs, const String &path, const String &pixels);
void ultraSubTxFile(FS &fs, const String &path); // ultra_send.inc (haelt 1,5 s zum Bestaetigen)
void ultraSubText(FS &fs, const String &path);   // ultra_sub.inc
static bool ultraEnds(const String &lower, std::initializer_list<const char *> ends) {
    for (const char *e : ends) if (lower.endsWith(e)) return true;
    return false;
}
// true = opened directly
static bool ultraOpenFile(FS &fs, const String &path) {
    String l = path; l.toLowerCase();
    if (l.endsWith(".sub")) { ultraSubTxFile(fs, path); return true; }
    if (&fs == &SD && ultraEnds(l, {".avi", ".mjpeg", ".mjpg", ".mp4", ".mov", ".mkv"})) { ultraVideoPlay(path); return true; }
    // before the player: Bruce counts every .txt as a ringtone (RTTTL), «Abspielen» is under «Mehr»
    if (ultraEnds(l, {".txt", ".log", ".json", ".conf", ".ini", ".md"})) { viewFile(fs, path); return true; }
#if defined(HAS_SPEAKER)
    if (isAudioFile(path)) { musicPlayerUI(&fs, path); return true; }
#endif
    return false;
}
// leave = the file browser closes afterwards (script started)
static void ultraFileMore(FS &fs, const String &folder, const String &path, bool &leave) {
    const String name = path.substring(path.lastIndexOf('/') + 1);
    String l = path; l.toLowerCase();
    std::vector<Option> o;
    const bool pinned = ultraIsPinned(fs, path);
    o.push_back({pinned ? "Lösen" : "Anheften", [&]() { if (ultraPin(fs, path, !pinned)) displaySuccess(pinned ? "Gelöst" : "Angeheftet", true); }});
    if (l.endsWith(".sub")) {
        o.push_back({"Senden", [&]() { ultraSubTxFile(fs, path); }});
        o.push_back({"In Text umwandeln", [&]() { ultraSubText(fs, path); }});
    }
#if defined(HAS_SPEAKER)
    if (isAudioFile(path)) o.push_back({"Abspielen", [&]() { musicPlayerUI(&fs, path); }});
#endif
    if (l.endsWith(".ir")) {
        o.push_back({"IR-Befehl wählen", [&]() { chooseCmdIrFile(&fs, path); }});
        o.push_back({"IR alle senden", [&]() { txIrFile(&fs, path); }});
    }
#if !defined(LITE_VERSION) && !defined(DISABLE_INTERPRETER)
    if (l.endsWith(".bjs") || l.endsWith(".js"))
        o.push_back({"Skript starten", [&]() { run_bjs_script_headless(fs, path); leave = true; }});
#endif
    if (l.endsWith(".enc")) {
        o.push_back({"Entschlüsseln", [&]() {
                         String t = readDecryptedFile(fs, path);
                         if (!t.length()) { displayError("Entschlüsseln fehlgeschlagen", true); return; }
                         t.trim();
                         displaySuccess(t, true);
                     }});
#if defined(USB_as_HID)
        o.push_back({"Entschlüsselt tippen", [&]() {
                         String t = readDecryptedFile(fs, path);
                         if (!t.length()) { displayError("Entschlüsseln fehlgeschlagen", true); return; }
                         t.trim();
                         key_input_from_string(t);
                     }});
#endif
    }
    if (l.endsWith(".csv")) {
        o.push_back({"Zu Wigle hochladen", [&]() { Wigle w; w.upload(&fs, path); }});
        o.push_back({"Ordner zu Wigle", [&]() { Wigle w; w.upload_all(&fs, folder); }});
        o.push_back({"Zu WDG hochladen", [&]() { WDGoWars w; w.upload(&fs, path); }});
        o.push_back({"Ordner zu WDG", [&]() { WDGoWars w; w.upload_all(&fs, folder); }});
    }
    if (!ultraIsPicture(name) && !ultraEnds(l, {".avi", ".mjpeg", ".mjpg", ".mp4", ".mov", ".mkv", ".mp3", ".wav"}))
        o.push_back({"Als Text ansehen", [&]() { viewFile(fs, path); }});
    o.push_back({"Neuer Ordner", [&]() { createFolder(fs, folder); }});
    if (&fs == &SD) o.push_back({"Auf Uhr-Speicher kopieren", [&]() { copyToFs(SD, LittleFS, path); }});
    if (&fs == &LittleFS && sdcardMounted) o.push_back({"Auf SD-Karte kopieren", [&]() { copyToFs(LittleFS, SD, path); }});
#if defined(USB_as_HID)
    if (path.endsWith(".txt")) {
        o.push_back({"BadUSB starten", [&]() {
                         ducky_startKb(hid_usb, false);
                         key_input(fs, path, hid_usb);
                         delete hid_usb;
                         hid_usb = nullptr;
                     }});
        o.push_back({"Per USB tippen", [&]() {
                         String t = readSmallFile(fs, path);
                         displayRedStripe("Tippt ..");
                         key_input_from_string(t);
                     }});
    }
#endif
    const size_t n = getFileSize(fs, path);
    if (n > 0 && n < SAFE_STACK_BUFFER_SIZE) {
        o.push_back({"QR-Code", [&]() { qrcode_display(readSmallFile(fs, path)); }});
        o.push_back({"CRC32", [&]() { displaySuccess(crc32File(fs, path), true); }});
        o.push_back({"MD5", [&]() { displaySuccess(md5File(fs, path), true); }});
    }
    o.push_back({"Zurück", []() {}});
    for (int at = 0; !leave && !returnToMenu && !ultraStopping() && fs.exists(path);) {
        at = loopOptions(o, MENU_TYPE_REGULAR, "Dateiaktionen", at); // after an action: same place again
        if (at <= 0 || at == (int)o.size() - 1) return; // 0 = pinned or not: the label changes
    }
}
static void ultraFileMenu(FS &fs, const String &folder, const String &name, String &selectName, bool &leave) {
    const String path = ultraJoin(folder, name);
    const std::vector<const char *> tiles = {"Infos", "Umbenennen", "Kopieren", "Verschieben", "Löschen", "Mehr"};
    // Back from an action returns to its tile; renamed, moved or deleted -> back to the list.
    for (int at = 0; !leave && !returnToMenu && !ultraStopping() && fs.exists(path);) {
        at = ultraTiles(name, tiles, at, false);
        Serial.printf("[Files] menu %d\n", at);
        switch (at) {
            case 0: ultraInfoView(fs, path, ""); break;
            case 1: watchRenameFile(fs, path, &selectName); break;
            case 2: watchMoveCopy(fs, path, false); break;
            case 3: watchMoveCopy(fs, path, true); break;
            case 4: watchDeleteFile(fs, path); break;
            case 5: ultraFileMore(fs, folder, path, leave); break;
            default: return;
        }
    }
}
// Hold on a folder. The old menu deleted a folder with everything in it without asking.
static void ultraFolderMenu(FS &fs, const String &folder, const String &name, String &selectName) {
    const String path = ultraJoin(folder, name);
    std::vector<Option> o = {
        {"Neuer Ordner", [&]() { createFolder(fs, folder); }},
        {"Umbenennen", [&]() { watchRenameFile(fs, path, &selectName); }},
        {"Löschen", [&]() {
             const String title = "Alles löschen?";
             std::vector<Option> yn = {{"Nein", []() {}}, {"Ja, alles löschen", []() {}},{name+"/",[](){}}};
             yn.back().enabled=false;
             if (loopOptions(yn, MENU_TYPE_REGULAR, title.c_str()) != 1 || returnToMenu) return;
             if (deleteFromSd(fs, path)) displaySuccess("Gelöscht", true);
             else displayError("Löschen fehlgeschlagen", true);
         }},
        {"Zurück", []() {}},
    };
    const String title = name + "/"; // a folder may be called like a Liri menu («Bilder»)
    loopOptions(o, MENU_TYPE_REGULAR, title.c_str());
}
// Dateien › Zuletzt: pinned files first, then the last five. Tap opens, hold shows the file menu.
void ultraRecentMenu() {
    String focus;
    for (int index = 0; !returnToMenu && !ultraStopping();) {
        setupSdCard();
        const std::vector<UltraRef> refs = ultraRefs(); // only files that exist now
        std::vector<Option> o;
        for (size_t i = 0; i < refs.size(); ++i) {
            const String name = refs[i].path.substring(refs[i].path.lastIndexOf('/') + 1);
            o.push_back({refs[i].pin ? name + " · Angeheftet" : name, []() {}, refs[i].pin});
            if (refs[i].path == focus) index = i;
        }
        if (o.empty()) { // same empty list as in Medien
            o = {{"Noch keine Dateien", []() {}}, {"Zurück", []() {}}};
            o[0].enabled = false;
            index = 1;
        }
        const uint32_t before = ultraTapSeq;
        index = loopOptions(o, MENU_TYPE_REGULAR, "Zuletzt", constrain(index, 0, (int)o.size() - 1));
        if (index < 0 || index >= (int)refs.size() || returnToMenu) return;
        FS &fs = refs[index].sd ? (FS &)SD : (FS &)LittleFS;
        const String path = refs[index].path;
        focus = path;
        String name = path.substring(path.lastIndexOf('/') + 1), low = path;
        low.toLowerCase();
        bool leave = false;
        if (ultraTapSeq != before && ultraHeldTapSeq == ultraTapSeq) {
            ultraFileMenu(fs, ultraParent(path), name, name, leave);
            focus = ultraJoin(ultraParent(path), name);
        } else if (ultraIsPicture(name)) {
            std::vector<String> one = {path};
            int at = 0;
            ultraViewImage(fs, one, at);
            ultraRecentAdd(fs, path);
        } else if (refs[index].sd && low.endsWith(".rssi")) ultraLevelFile(path);
        else if (ultraOpenFile(fs, path)) ultraRecentAdd(fs, path);
        else ultraFileMenu(fs, ultraParent(path), name, name, leave);
        if (leave) return;
    }
}
#endif
String loopSD(FS &fs, bool filePicker, const String &allowed_ext, String rootPath, bool interpreter,
              LoopSdCtx *ctx) {
    delay(10);
    String floor = (ctx && ctx->floor.length()) ? ctx->floor : String("/");
    String hint = ctx ? ctx->missingHint : String("");
#if __has_include(<ultra_ui.h>)
    // E3c: every SD list (not only Sub-GHz) asks «Keine SD-Karte» with retry instead of an error.
    if (&fs == &SD) {
        while (!setupSdCard()) {
            std::vector<Option> o = {{"Erneut prüfen", []() {}}, {"Zurück", []() {}}};
            if (loopOptions(o, MENU_TYPE_SUBMENU, "Keine SD-Karte") != 0 || returnToMenu) return "";
        }
    }
    // E1/B3: Bruce NFC callers start in /BruceRFID; on this watch the dumps may live in /NFC.
    if (!ctx && rootPath.equalsIgnoreCase("/BruceRFID") && !fs.exists(rootPath) && fs.exists("/NFC"))
        rootPath = "/NFC";
    if (!hint.length() && rootPath != "/") hint = rootPath + " fehlt - SD-Wurzel";
#endif
    if (!fs.exists(rootPath)) {
        Serial.println("loopSD-> 1st exist test failed");
        rootPath = "/";
        if (hint.length()) {
            displayInfo(hint, false);
            delay(1200);
        }
        if (!fs.exists(rootPath)) {
            Serial.println("loopSD-> 2nd exist test failed");
            if (&fs == &SD) {
                closeSdCard();
                displayError("SD Read/Mount Error", true);
            }
            return "";
        }
    }

    if (floor != "/" && !fs.exists(floor)) floor = "/";
    // A start below the floor would trap Back; a start outside it moves the floor to the root.
    if (floor != "/" && !(rootPath.equalsIgnoreCase(floor) ||
                          rootPath.substring(0, floor.length() + 1).equalsIgnoreCase(floor + "/")))
        floor = "/";
    String result = "";
    String selectName = ctx ? ctx->select : String("");
    bool othersMode = false; // inside "Andere Ordner" (SD root); Back at "/" returns to the floor
    String savedFloor;
    const short PAGE_JUMP_SIZE = (tftHeight - 20) / (LH * FM);
    bool reload = false;
    bool exit = false;
    int index = 0;
    String Folder = rootPath;
    String PreFolder = rootPath;
#if __has_include(<ultra_ui.h>)
    canvasHoldFlush(400); // 22.12.2026 user: kein Zwischenbild, altes Bild bleibt bis der neue Bildschirm steht
#endif
    tft.drawPixel(0, 0, 0);
    tft.fillScreen(bruceConfig.bgColor); // TODO: Does only the T-Embed CC1101 need this?
    tft.drawRoundRect(5, 5, tftWidth - 10, tftHeight - 10, 5, bruceConfig.priColor);
    if (&fs == &SD) {
        if (!setupSdCard()) {
            displayError("Fail Mounting SD", true);
            return "";
        }
    }
    std::vector<Option> sdOptions;
    auto rebuildSdOptions = [&]() {
        sdOptions.clear();
        for (auto &f : fileList) {
            String label = f.filename + (f.folder && !f.operation ? "/" : "");
            if (f.operation && f.folder) label = f.filename + " >"; // "Andere Ordner"
            else if (ctx && ctx->label && !f.operation) label = ctx->label(Folder, f);
            Option opt(label, []() {});
            // Matches the colors the old listFiles() drew: folders dimmer than files, "> Back" in
            // ALCOLOR; plain files keep drawOptions()'s default (fgcolor) by leaving hasColor unset.
            if (f.operation && !f.folder) {
                if(fileList.size()==1){opt.label="Ordner leer · Zurück";sdOptions.push_back(opt);continue;}
                opt.hasColor = true;
                opt.color = ALCOLOR;
            } else if (f.folder) {
                opt.hasColor = true;
                opt.color = getColorVariation(bruceConfig.priColor);
            }
            sdOptions.push_back(opt);
        }
    };
    // Reads the folder, applies the caller's order and the "Andere Ordner" row.
    auto readList = [&]() {
        readFs(fs, Folder, allowed_ext);
        if (ctx && ctx->less && fileList.size() > 1) {
            const String folderNow = Folder;
            auto less = ctx->less;
            std::stable_sort(fileList.begin(), fileList.end() - 1, [&](const FileList &a, const FileList &b) {
                return less(folderNow, a, b);
            });
        }
        if (ctx && ctx->othersRow && !othersMode && floor != "/" && Folder.equalsIgnoreCase(floor)) {
            FileList others;
            others.filename = "Andere Ordner";
            others.folder = true;
            others.operation = true;
            fileList.insert(fileList.end() - 1, others);
        }
        rebuildSdOptions();
    };
    // Back rule: restore the entry we came from; else keep the position (neighbour after delete).
    auto applySelect = [&]() {
        if (selectName.length()) {
            for (size_t i = 0; i < fileList.size(); ++i) {
                if (fileList[i].filename == selectName) {
                    index = i;
                    break;
                }
            }
            selectName = "";
        }
        if (index >= (int)fileList.size()) index = fileList.size() >= 2 ? fileList.size() - 2 : 0;
        if (index < 0) index = 0;
    };
    readList();
    applySelect();

    while (1) {
        if (exit) break; // stop this loop and return to the previous loop

        if (strcmp(PreFolder.c_str(), Folder.c_str()) != 0 || reload) {
#if __has_include(<ultra_ui.h>)
            canvasHoldFlush(400); // 22.12.2026 user: kein Zwischenbild, altes Bild bleibt bis der neue Bildschirm steht
#endif
            tft.fillScreen(bruceConfig.bgColor);
            tft.drawRoundRect(5, 5, tftWidth - 10, tftHeight - 10, 5, bruceConfig.priColor);
            Serial.println("reload to read: " + Folder);
            readList();
            PreFolder = Folder;
            applySelect();
            reload = false;
        }
        if (sdOptions.size() < 2) readList();
#if __has_include(<ultra_ui.h>)
        const uint32_t beforeTap=ultraTapSeq;
#endif
        index = loopOptions(
#if __has_include(<ultra_ui.h>)
            sdOptions, MENU_TYPE_REGULAR,
            Folder != "/" ? Folder.c_str() : (&fs == &SD ? "SD-Karte" : "Uhr-Speicher"), // E1: title = where you are, not "Menu"
#else
            sdOptions, MENU_TYPE_REGULAR, "",
#endif
            index, interpreter, true, PAGE_JUMP_SIZE, false
        );

        if (index < 0) { // ESC
        BACK_FOLDER:
            if (othersMode && Folder == "/") {
                othersMode = false;
                floor = savedFloor;
                Folder = savedFloor;
                selectName = "Andere Ordner";
                index = 0;
                continue;
            }
            if (Folder == "/" || Folder.equalsIgnoreCase(floor)) break;
            selectName = Folder.substring(Folder.lastIndexOf('/') + 1); // focus the folder we leave
            Folder = Folder.substring(0, Folder.lastIndexOf('/'));
            if (Folder == "") Folder = "/";
            Serial.println("Going to folder: " + Folder);
            index = 0;
            continue;
        }

        bool isFolder = fileList[index].folder == true && fileList[index].operation == false;
        bool isBack = fileList[index].operation == true && fileList[index].folder == false;
        if (fileList[index].operation && fileList[index].folder) { // "Andere Ordner": SD root, same filter
            othersMode = true;
            savedFloor = floor;
            floor = "/";
            Folder = "/";
            index = 0;
            continue;
        }

#if __has_include(<ultra_ui.h>)
        if (!isFolder && !isBack && ultraTapSeq!=beforeTap && ultraHeldTapSeq==ultraTapSeq) {
            const String name=fileList[index].filename;
            selectName=name; // gone after delete -> position stays (neighbour)
            ultraFileMenu(fs,Folder,name,selectName,exit);
            reload=true;
            continue;
        }
        // 22.12.: a tap on a picture opens it full screen (Back returns here, same file selected).
        if (!isFolder && !isBack && ultraIsPicture(fileList[index].filename) &&
            (!filePicker || (ctx && ctx->viewer))) {
            // All pictures of this folder in list order: swipe left/right in the viewer.
            std::vector<String> pics;
            int at=0;
            for(int k=0;k<(int)fileList.size();k++){
                if(fileList[k].folder || fileList[k].operation || !ultraIsPicture(fileList[k].filename))continue;
                if(k==index)at=pics.size();
                pics.push_back(Folder+(Folder=="/"?"":"/")+fileList[k].filename);
            }
            const int r=ultraViewImage(fs,pics,at);
            if(at>=0 && at<(int)pics.size())ultraRecentAdd(fs,pics[at]);
            // last shown picture stays selected; all gone after delete -> position stays (neighbour)
            selectName=pics.empty()?fileList[index].filename:pics[at].substring(pics[at].lastIndexOf('/')+1);
            reload=true;
            if(r==1 && ctx && ctx->viewer)break; // picture picker: used -> back to the caller
            continue;
        }
#endif
        if (filePicker && !isFolder && !isBack) {
            result = Folder + (Folder == "/" ? "" : "/") + fileList[index].filename;
            break;
        }

#if __has_include(<ultra_ui.h>)
        // The touch task already knows whether the finger was held: no fixed 0.5 s wait per folder.
        const bool held = ultraTapSeq != beforeTap && ultraHeldTapSeq == ultraTapSeq;
        if (isBack && !held) goto BACK_FOLDER;
        if (isBack || isFolder) {
            if (isFolder && !held) {
                Folder = Folder + (Folder == "/" ? "" : "/") + fileList[index].filename;
                Serial.println(Folder);
                index = 0;
                continue;
            }
            if (isBack) createFolder(fs, Folder);
            else {
                selectName = fileList[index].filename;
                const String name = selectName;
                ultraFolderMenu(fs, Folder, name, selectName);
            }
            reload = true;
            continue;
        }
        {
            const String name = fileList[index].filename;
            selectName = name;
            fileList.clear();  // memory for the viewer
            sdOptions.clear();
            ultraRecentAdd(fs, ultraJoin(Folder, name));
            if (!ultraOpenFile(fs, ultraJoin(Folder, name))) ultraFileMenu(fs, Folder, name, selectName, exit);
            reload = true;
            continue;
        }
#else
        LongPress = true;
        unsigned long LongPressTmp = millis();
        while (millis() - LongPressTmp < 500) { vTaskDelay(pdMS_TO_TICKS(10)); }
        LongPress = false;
        bool longPressDetected = check(SelPress);

        if (isBack) {
            if (longPressDetected) {
                options = {
                    {"New Folder", [=, &fs]() { createFolder(fs, Folder); }},
                };
                if (fileToCopy != "") options.push_back({"Paste", [=, &fs]() { pasteFile(fs, Folder); }});
                options.push_back({"Close Menu", [&]() { yield(); }});
                options.push_back({"Main Menu", [&]() { exit = true; }});
                loopOptions(options);
                tft.drawRoundRect(5, 5, tftWidth - 10, tftHeight - 10, 5, bruceConfig.priColor);
                reload = true;
            } else {
                goto BACK_FOLDER;
            }
        } else if (isFolder) {
            if (longPressDetected) {
                options = {
                    {"New Folder", [=, &fs]() { createFolder(fs, Folder); }},
                    {"Rename",
                     [=, &fs]() {
                         renameFile(fs, Folder + (Folder == "/" ? "" : "/") + fileList[index].filename, fileList[index].filename);
                     }},
                    {"Delete", [=, &fs]() { deleteFromSd(fs, Folder + "/" + fileList[index].filename); }},
                    {"Close Menu", [&]() { yield(); }},
                    {"Main Menu", [&]() { exit = true; }},
                };
                selectName = fileList[index].filename;
                loopOptions(options);
                tft.drawRoundRect(5, 5, tftWidth - 10, tftHeight - 10, 5, bruceConfig.priColor);
                reload = true;
            } else {
                Folder = Folder + (Folder == "/" ? "" : "/") + fileList[index].filename;
                Serial.println(Folder);
                index = 0;
            }
        } else {
            String filepath = Folder + (Folder == "/" ? "" : "/") + fileList[index].filename;
            String filename = fileList[index].filename;
            Serial.println(filepath + " --> " + filename);
            selectName = filename; // back from the file menu: same file selected
            fileList.clear();  // Clear memory to allow other functions to work better
            sdOptions.clear(); // its parallel display list too

            options = {
                {"View File",  [=, &fs]() { viewFile(fs, filepath); }            },
                {"File Info",  [=, &fs]() { fileInfo(fs, filepath); }            },
                {"Rename",     [=, &fs]() { renameFile(fs, filepath, filename); }},
                {"Copy",       [=, &fs]() { copyFile(fs, filepath); }            },
                {"Delete",     [=, &fs]() { deleteFromSd(fs, filepath); }        },
                {"New Folder", [=, &fs]() { createFolder(fs, Folder); }          },
            };
            if (fileToCopy != "") options.push_back({"Paste", [=, &fs]() { pasteFile(fs, Folder); }});
            if (&fs == &SD)
                options.push_back({"Copy->LittleFS", [=]() { copyToFs(SD, LittleFS, filepath); }});
            if (&fs == &LittleFS && sdcardMounted)
                options.push_back({"Copy->SD", [=]() { copyToFs(LittleFS, SD, filepath); }});

            // custom file formats commands added in front
            String lowerPath = filepath; // E1/B5: .JPG, .jpeg etc. also get "View Image"
            lowerPath.toLowerCase();
            if (lowerPath.endsWith(".jpg") || lowerPath.endsWith(".jpeg") || lowerPath.endsWith(".gif") ||
                lowerPath.endsWith(".bmp") || lowerPath.endsWith(".png"))
                options.insert(options.begin(), {"View Image", [&]() {
                                                     drawImg(fs, filepath, 0, 0, true, -1);
                                                     delay(750);
                                                     while (!check(AnyKeyPress))
                                                         vTaskDelay(10 / portTICK_PERIOD_MS);
                                                 }});
            if (filepath.endsWith(".ir")) {
                options.insert(options.begin(), {"IR Choose cmd", [&]() {
                                                     delay(200);
                                                     chooseCmdIrFile(&fs, filepath);
                                                 }});
                options.insert(options.begin(), {"IR Tx SpamAll", [&]() {
                                                     delay(200);
                                                     txIrFile(&fs, filepath);
                                                 }});
            }
            if (filepath.endsWith(".sub"))
                options.insert(options.begin(), {"Subghz Tx", [&]() {
                                                     delay(200);
                                                     // Liri: SX1262 path (ultra_send.inc), not Bruce single-pin RF
                                                     extern void ultraSubTxFile(FS &, const String &);
                                                     ultraSubTxFile(fs, filepath);
                                                 }});
            if (filepath.endsWith(".csv")) {
                options.insert(options.begin(), {"Wigle Upload", [&]() {
                                                     delay(200);
                                                     Wigle wigle;
                                                     wigle.upload(&fs, filepath);
                                                 }});
                options.insert(options.begin(), {"Wigle Up All", [&]() {
                                                     delay(200);
                                                     Wigle wigle;
                                                     wigle.upload_all(&fs, Folder);
                                                 }});
                options.insert(options.begin(), {"WDG Upload", [&]() {
                                                     delay(200);
                                                     WDGoWars wdg;
                                                     wdg.upload(&fs, filepath);
                                                 }});
                options.insert(options.begin(), {"WDG Up All", [&]() {
                                                     delay(200);
                                                     WDGoWars wdg;
                                                     wdg.upload_all(&fs, Folder);
                                                 }});
            }
#if !defined(LITE_VERSION) && !defined(DISABLE_INTERPRETER)
            if (filepath.endsWith(".bjs") || filepath.endsWith(".js")) {
                options.insert(options.begin(), {"JS Script Run", [&]() {
                                                     delay(200);
                                                     run_bjs_script_headless(fs, filepath);
                                                     exit = true;
                                                 }});
            }
#endif
#if defined(USB_as_HID)
            if (filepath.endsWith(".txt")) {
                options.push_back({"BadUSB Run", [&]() {
                                       ducky_startKb(hid_usb, false);
                                       key_input(fs, filepath, hid_usb);
                                       delete hid_usb;
                                       hid_usb = nullptr;
                                       // TODO: reinit serial port
                                   }});
                options.push_back({"USB HID Type", [&]() {
                                       String t = readSmallFile(fs, filepath);
                                       displayRedStripe("Typing");
                                       key_input_from_string(t);
                                   }});
            }
            if (filepath.endsWith(".enc")) { // encrypted files
                options.insert(options.begin(), {"Decrypt+Type", [&]() {
                                                     String plaintext = readDecryptedFile(fs, filepath);
                                                     if (plaintext.length() == 0)
                                                         return displayError(
                                                             "Decryption failed", true
                                                         ); // file is too big or cannot read, or cancelled
                                                     // else
                                                     plaintext.trim(); // remove newlines
                                                     key_input_from_string(plaintext);
                                                 }});
            }
#endif
            if (filepath.endsWith(".enc")) { // encrypted files
                options.insert(options.begin(), {"Decrypt+Show", [&]() {
                                                     String plaintext = readDecryptedFile(fs, filepath);
                                                     delay(200);
                                                     if (plaintext.length() == 0)
                                                         return displayError("Decryption failed", true);
                                                     plaintext.trim(); // remove newlines
                                                                       // if(plaintext.length()<..)
                                                     displaySuccess(plaintext, true);
                                                     // else
                                                     // TODO: show in the text viewer
                                                 }});
            }
#if defined(HAS_SPEAKER)
            if (isAudioFile(filepath))
                options.insert(options.begin(), {"Play Audio", [&]() {
                                                     delay(200);
                                                     check(AnyKeyPress);
                                                     // playAudioFile(&fs, filepath);
                                                     musicPlayerUI(&fs, filepath);
                                                 }});
#endif
            // generate qr codes from small files (<3K)
            size_t filesize = getFileSize(fs, filepath);
            // Serial.println(filesize);
            if (filesize < SAFE_STACK_BUFFER_SIZE && filesize > 0) {
                options.push_back({"QR code", [&]() {
                                       delay(200);
                                       qrcode_display(readSmallFile(fs, filepath));
                                   }});
                options.push_back({"CRC32", [&]() {
                                       delay(200);
                                       displaySuccess(crc32File(fs, filepath), true);
                                   }});
                options.push_back({"MD5", [&]() {
                                       delay(200);
                                       displaySuccess(md5File(fs, filepath), true);
                                   }});
            }
            options.push_back({"Close Menu", [&]() { yield(); }});
            options.push_back({"Main Menu", [&]() { exit = true; }});
            loopOptions(options);
            tft.drawRoundRect(5, 5, tftWidth - 10, tftHeight - 10, 5, bruceConfig.priColor);
            reload = true;
        }
#endif
    }
    fileList.clear();
    return result;
}

/*********************************************************************
**  Function: viewFile
**  Display file content
**********************************************************************/
void viewFile(FS &fs, const String &filepath) {
#if __has_include(<ultra_ui.h>)
    ultraTextView(fs, filepath);
#else
    File file = fs.open(filepath, FILE_READ);
    if (!file) return;

    ScrollableTextArea area = ScrollableTextArea("VIEW FILE");
    area.fromFile(file);

    file.close();

    area.show();
#endif
}
/*********************************************************************
**  Function: checkLittleFsSize
**  Check if there are more then 4096 bytes available for storage
**********************************************************************/
bool checkLittleFsSize() {
    if ((LittleFS.totalBytes() - LittleFS.usedBytes()) < 4096) {
        displayError("LittleFS is Full", true);
        return false;
    } else return true;
}

/*********************************************************************
**  Function: checkLittleFsSize
**  Check if there are more then 4096 bytes available for storage
**********************************************************************/
bool checkLittleFsSizeNM() { return (LittleFS.totalBytes() - LittleFS.usedBytes()) >= 4096; }

/*********************************************************************
**  Function: getFsStorage
**  Function will return true and FS will point to SDFS if available
**  and LittleFS otherwise. If LittleFS is full it wil return false.
**********************************************************************/
bool getFsStorage(FS *&fs) {
    // don't try to mount SD Card if not previously mounted
    if (sdcardMounted) fs = &SD;
    else if (checkLittleFsSize()) fs = &LittleFS;
    else return false;

    return true;
}

/*********************************************************************
**  Function: fileInfo
**  Display file info
**********************************************************************/
void fileInfo(FS &fs, const String &filepath) {
#if __has_include(<ultra_ui.h>)
    ultraInfoView(fs, filepath, "");
#else
    File file = fs.open(filepath, FILE_READ);
    if (!file) return;

    int bytesize = file.size();
    float filesize = bytesize;
    String unit = "B";

    time_t modifiedTime = file.getLastWrite();

    if (filesize >= 1000000) {
        filesize /= 1000000.0;
        unit = "MB";
    } else if (filesize >= 1000) {
        filesize /= 1000.0;
        unit = "kB";
    }

    drawMainBorderWithTitle("FILE INFO");
    padprintln("");
    padprintln("Path: " + filepath);
    padprintln("");
    padprintf("Bytes: %d\n", bytesize);
    padprintln("");
    padprintf("Size: %.02f %s\n", filesize, unit.c_str());
    padprintln("");
    padprintf("Modified: %s\n", ctime(&modifiedTime));

    file.close();
    delay(100);

    while (!check(EscPress) && !check(SelPress)) { delay(100); }

#endif
}

/*********************************************************************
**  Function: createNewFile
**  Function will save a file into FS. If file already exists it will
**  append a version number to the file name.
**********************************************************************/
File createNewFile(FS *&fs, String filepath, String filename) {
    int extIndex = filename.lastIndexOf('.');
    String name = filename.substring(0, extIndex);
    String ext = filename.substring(extIndex);

    if (filepath.endsWith("/")) filepath = filepath.substring(0, filepath.length() - 1);
    if (!(*fs).exists(filepath)) (*fs).mkdir(filepath);

    name = filepath + "/" + name;

    if ((*fs).exists(name + ext)) {
        int i = 1;
        name += "_";
        while ((*fs).exists(name + String(i) + ext)) i++;
        name += String(i);
    }

    Serial.println("Creating file: " + name + ext);
    File file = (*fs).open(name + ext, FILE_WRITE);
    return file;
}
