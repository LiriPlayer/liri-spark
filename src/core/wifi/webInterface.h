#ifndef __WEB_INTERFACE_H__
#define __WEB_INTERFACE_H__

#include <ESPmDNS.h>
#include <SD.h>
#include <SPI.h>
#include <WebServer.h>
#include <WiFi.h>

// Weg 2 (23.12.2026): synchroner WebServer statt AsyncWebServer/AsyncTCP, gleich wie Evil Portal (S6).
// stop() gibt Port 80 SOFORT frei (NetworkServer::begin() setzt SO_REUSEADDR) -> kein ERR_USE (-8)
// beim schnellen Neustart, auch wenn eine alte Browser-Verbindung noch in TIME_WAIT haengt. Der
// synchrone Server wird von einer eigenen Pump-Task bedient (handleClient()), damit die WebUI wie
// bisher im Hintergrund weiterlaeuft (die AsyncTCP-Task uebernahm das frueher). _server ist
// protected -> Subklasse liest den echten Listen-Status fuer die Diagnose.
class WebUiServer : public WebServer {
public:
    explicit WebUiServer(uint16_t port = 80) : WebServer(port) {}
    bool isListening() { return (bool)_server; }
};

extern WebUiServer *server; // used to check if the webserver is running

// function defaults
String humanReadableSize(uint64_t bytes);
String listFiles(FS &fs, const String &folder);
String readLineFromFile(File myFile);

void loopOptionsWebUi();

void serveWebUIFile(const String &filename, const char *contentType);
void serveWebUIFile(
    const String &filename, const char *contentType, bool gzip, const uint8_t *originaFile,
    uint32_t originalFileSize
);
void configureWebServer();
void startWebUi(bool mode_ap = false);
void stopWebUi();
void cleanlyStopWebUiForWiFiFeature();

#endif
