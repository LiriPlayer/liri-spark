// Included by LoRaRF.cpp only on the Ultra.
// Radio for the MeshCore client (ultra_meshcore.cpp). nullptr = the reason was already shown.
SX1262 *ultraMeshRadioOpen(bool quiet) {
    loraRadioVariant = LoRaRadioVariant::SX1262;
    loraQuiet = quiet;
    const bool started = startLoraRadio(UltraTx::centerMHz);
    loraQuiet = false;
    if (!started) return nullptr;
    lora1262->clearDio1Action();
    int rc = lora1262->standby();
    if (!rc) rc = lora1262->setFrequency(869.618f);
    if (!rc) rc = lora1262->setBandwidth(62.5f);
    if (!rc) rc = lora1262->setSpreadingFactor(8);
    if (!rc) rc = lora1262->setCodingRate(8);
    if (!rc) rc = lora1262->setSyncWord(0x12);
    if (!rc) rc = lora1262->setPreambleLength(32);
    if (!rc) rc = lora1262->setCRC(1);
    if (!rc) rc = lora1262->setCurrentLimit(140);
    if (!rc) rc = lora1262->setOutputPower(UltraTx::meshDbm);
    if (!rc) rc = lora1262->setRxBoostedGainMode(true);
    Serial.printf("[MeshCore] Funk 869.618 MHz SF8 62.5 kHz CR8 %d dBm rc=%d\n", int(UltraTx::meshDbm), rc);
    if (!rc) return lora1262;
    intlora = false;
    lora1262->sleep(false);
    clearLoraRadio();
    return nullptr;
}
void ultraMeshRadioClose() {
    intlora = false;
    if (!lora1262) return;
    lora1262->clearDio1Action();
    lora1262->standby();
    lora1262->sleep(false);
    clearLoraRadio();
}
