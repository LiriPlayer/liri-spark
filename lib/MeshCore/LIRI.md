Quelle: github.com/meshcore-dev/MeshCore, companion-v1.19.0 (a2921870ce519bc05db29e1a8aa6d717ba19624c), MIT, siehe LICENSE.
ed25519: Orson Peters, zlib-Lizenz, siehe src/ed25519/license.txt.
Nur der Protokollkern und der Chat-Client, ohne Funk-, Bluetooth- und Boardteile.
Änderungen:
- src/MeshCore.h: MAX_CONTACTS 350, MAX_GROUP_CHANNELS 8 fest (Klassengrösse muss überall gleich sein)
- src/Identity.cpp: Pfad "ed25519/ed_25519.h"
- src/ed25519: sha512* -> mc_sha512* (Namenskonflikt mit LibSSH möglich)
- src/helpers/StaticPoolPacketManager: gibt seinen Speicher beim Schliessen frei
- src/base64.hpp: eigener kleiner Ersatz für densaugeo/base64 auf mbedtls
