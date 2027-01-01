#ifndef __EVIL_PORTAL_H__
#define __EVIL_PORTAL_H__

#include <DNSServer.h>
#include <WebServer.h>
#include <globals.h>
#include <WiFiType.h>

// Weg 2 (23.12.2026): synchroner WebServer statt AsyncWebServer/AsyncTCP.
// stop() gibt Port 80 SOFORT frei und NetworkServer::begin() setzt SO_REUSEADDR
// -> kein ERR_USE (-8) beim Neustart, auch wenn eine alte Handy-Verbindung noch
// in TIME_WAIT haengt. _server ist protected -> Subklasse liest den echten
// Listen-Status fuer die ehrliche Fehleranzeige.
class PortalWebServer : public WebServer {
public:
    explicit PortalWebServer(uint16_t port = 80) : WebServer(port) {}
    bool isListening() { return (bool)_server; }
};

class EvilPortal {
public:
    EvilPortal(
        String tssid = "", uint8_t channel = 6, bool deauth = false, bool verifyPwd = false,
        bool autoMode = false, bool backgroundMode = false, String templateFile = ""
    );
    ~EvilPortal();

    bool setup(void);
    void beginAP(void);
    void setupRoutes(void);
    void loop(void);
    void processRequests(void);

    bool hasCredentials();
    String getCapturedSSID();
    String getCapturedPassword();

    DNSServer &getDNSServer() { return *dnsServer; }
    String getApName() { return apName; }
    uint8_t getChannel() { return _channel; }
    bool isBackgroundMode() { return _backgroundMode; }

    void setBaseDuration(uint16_t seconds);
    void setExtendedDuration(uint16_t seconds);
    void checkAndExtendDuration();
    bool hasRecentActivity();
    bool hasRecentPageView();
    void recordPageView();
    bool shouldTerminate();

private:
    String apName = "Free Wifi";
    uint8_t _channel;
    bool _deauth;
    bool isDeauthHeld = false;
    bool _verifyPwd;
    bool _autoMode;
    bool _backgroundMode;
    String _autoTemplateFile;

    wifi_mode_t _originalWifiMode;
    bool _wifiWasConnected;

    PortalWebServer webServer;

    DNSServer *dnsServer = nullptr;
    IPAddress apGateway;

    String outputFile = "default_creds.csv";

    String htmlPage;
    String htmlFileName;
    bool isDefaultHtml = true;
    FS *fsHtmlFile;

    String lastCred;
    int totalCapturedCredentials = 0;
    int previousTotalCapturedCredentials = -1;
    String capturedCredentialsHtml = "";
    bool verifyPass = false;
    bool _pendingWifiRestart = false;

    uint16_t _baseDurationSec = 15;
    uint16_t _extendedDurationSec = 60;
    unsigned long _lastActivityTime = 0;
    bool _durationExtended = false;
    unsigned long _launchTime = 0;
    unsigned long _lastPageViewTime = 0;

    void portalController();
    void credsController();

    bool verifyCreds(String &Ssid, String &Password);
    void restartWiFi(bool reset = true);
    void resetCapturedCredentials(void);
    void printDeauthStatus(void);
    void printLastCapturedCredential(void);
    void loadCustomHtml(void);
    bool loadCustomHtmlFromPath(const String &path);
    void loadDefaultHtml(void);
    void loadDefaultHtml_one(void);
    String wifiLoadPage(void);
    void saveToCSV(const String &csvLine, bool IsAPname = false);
    void drawScreen(void);

    String getHtmlTemplate(const String &body);
    String creds_GET(void);
    String ssid_GET(void);
    String ssid_POST(void);

    void apName_from_keyboard(void);
};

#endif
