#ifndef __SD_FUNCTIONS_H__
#define __SD_FUNCTIONS_H__

#include <FS.h>
#include <LittleFS.h>
#include <SD.h>
#include <SPI.h>

struct FileList {
    String filename;
    bool folder;
    bool operation;
};

// extern SPIClass sdcardSPI;

bool setupLittleFS(uint8_t maxFiles = 3);

bool setupSdCard(uint8_t maxFiles = 3);

void closeSdCard();

bool ToggleSDCard();

bool deleteFromSd(FS fs, String path);

bool renameFile(FS fs, String path, String filename);

bool copyFile(FS fs, String path);

bool copyToFs(FS from, FS to, String path, bool draw = true);

bool pasteFile(FS fs, String path);

bool createFolder(FS fs, String path);

bool folderExists(FS fs, String path);

String readLineFromFile(File myFile);

String readSmallFile(FS &fs, const String &filepath);

char *readBigFile(FS *fs, const String &filepath, bool binary = false, size_t *fileSize = NULL);

String md5File(FS &fs, const String &filepath);

String crc32File(FS &fs, const String &filepath);

void readFs(FS &fs, const String &folder, const String &allowed_ext = "*");

bool sortList(const FileList &a, const FileList &b);

// Per-call picker context (replaces the old one-shot globals loopSdSelect/loopSdBackExits).
// Without a context loopSD behaves as before, except that Back always returns to where you came
// from: going up selects the folder you left, returning from a file menu keeps the file selected.
struct LoopSdCtx {
    String floor;         // Back in this folder leaves the picker ("" = "/")
    String select;        // entry to preselect in the start folder (file or folder name)
    String missingHint;   // shown briefly when the start folder is missing ("" = silent)
    bool othersRow = false;   // at the floor: extra row "Andere Ordner" = SD root, same filter
    bool viewer = false;      // picker: tap on a picture opens the viewer; using it leaves
    // Optional order and display label for a folder's entries (folder = full path of the list).
    bool (*less)(const String &folder, const FileList &a, const FileList &b) = nullptr;
    String (*label)(const String &folder, const FileList &f) = nullptr;
};

String loopSD(
    FS &fs, bool filePicker = false, const String &allowed_ext = "*", String rootPath = "/",
    bool interpreter = false, LoopSdCtx *ctx = nullptr
);

void viewFile(FS &fs, const String &filepath);

bool checkLittleFsSize();

bool checkLittleFsSizeNM(); // Don't display msg

bool getFsStorage(FS *&fs);

void fileInfo(FS &fs, const String &filepath);

File createNewFile(FS *&fs, String filepath, String filename);

#endif
