// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "radio.h"
#if CONFIG_PEDALFUNK_TX_BAND_MODE_5G
#include "radio_tx.h"
#endif
#include "air_time.h"
#include "usb_link.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "sdkconfig.h"
#include <stdatomic.h>
#include <string.h>

static const char* TAG = "radio";

/*
 * Undokumentierte Funktionen aus libphy.a des ESP32-C5 (bekannt durch OpenTrafficMap, GLT26).
 * Die Bedeutung der übrigen Parameter ist unbekannt; übergeben wird, was dort funktioniert.
 * ESP-IDF ist deshalb fest auf v6.1 – mit einer anderen Version können sie sich ändern.
 */
extern void phy_11p_set(int enable, int unknown);
extern void phy_change_channel(int frequency_mhz, int unknown1, int unknown2, int unknown3);
#if CONFIG_PEDALFUNK_TX_DIAGNOSE_CHANFREQ
/*
 * Signaturen aus ESPARGOS/esp-sdr (main/targets/esp32c5/tuning.h), dort für den Empfang erprobt:
 * die Frequenz geht direkt in MHz, ohne Umweg über einen WLAN-Kanal. Der Modus wählt den
 * PHY-Zweig – 0 für 11 bis 23 MHz, 1 für 24 bis 48 MHz.
 *
 * phy_pbus_xpd_tx_on ist das Gegenstück zu phy_pbus_xpd_tx_off, mit dem esp-sdr den Sender
 * abschaltet. Wir wollen das Umgekehrte, deshalb der Versuch.
 *
 * Achtung, am 2026-11-09 aus dem Disassemblat korrigiert: Die Funktion nimmt **zwei** Argumente,
 * nicht keines. Beide werden in s-Registern über interne Aufrufe hinweg gerettet und landen als
 * Feldwerte in phy_pbus_force_test() und phy_pbus_set_dco() – es sind Kalibrierwerte, keine
 * Schalter, und welche Werte richtig sind, ist nicht abgeleitet. Vorher stand hier void(void):
 * der Aufruf lief damit mit undefinierten Registerinhalten. Das ist der Grund, warum der Befund
 * zu diesem Zweig („phy_set_chanfreq stimmt nicht nutzbar um", docs/senden.md) unter Vorbehalt
 * steht – der Versuch war nicht der, für den er gehalten wurde.
 */
extern void phy_set_chanfreq(unsigned mhz, unsigned mode);
extern void phy_pbus_xpd_tx_on(int calibration1, int calibration2);
/*
 * Die Nachbehandlung, die esp-sdr nach dem Umstimmen fährt. Ohne sie bleibt die PHY stumm: Ein
 * erster Versuch nur mit phy_set_chanfreq empfing null Rahmen, wo phy_change_channel 2763 liefert.
 * Die Frequenzumstellung wirkt also, die Sequenz war unvollständig.
 */
extern void phy_pbus_workmode(void);
// Nimmt nach dem Disassemblat vermutlich mehr als ein Argument; der Empfang läuft damit
// nachweislich (2763 Rahmen), deshalb unverändert übernommen wie bei esp-sdr
extern void phy_pbus_xpd_rx_on(unsigned enable);
extern void phy_set_rxclk_en(unsigned enable);
#endif

// Ein 5-GHz-Kanal nahe 5900 MHz, bevor die PHY auf die eigentliche Frequenz geht
#define NEARBY_WIFI_CHANNEL 140
// Spanne, in der 5-GHz-Kanäle überhaupt liegen können (Kanal 36 bis 177)
#define LOWEST_REGULAR_MHZ 5180
#define HIGHEST_REGULAR_MHZ 5885
// Frame Control, Duration, Adresse 1
#define MINIMUM_FRAME_SIZE 10
/*
 * Messfenster der Kanalauslastung. 100 ms sind das TCBR der Norm und das Abtastintervall, das
 * Vanetzas Zustandsmaschine erwartet.
 */
#define BUSY_WINDOW_US 100000
// Darüber gilt der Kanal laut Norm als belegt
#define BUSY_THRESHOLD_DBM (-85)

static atomic_bool ready;
static atomic_uint_fast32_t received;
static atomic_uint_fast32_t frames_seen;
static atomic_uint_fast32_t rx_errors;
static atomic_uint_fast32_t not_broadcast;
static atomic_uint_fast32_t bad_length;
static atomic_uint_fast32_t phy_reapplied;
static uint16_t frequency;
static atomic_int mode = RADIO_MODE_NORMAL;
// Kanalauslastung: Luftzeit im laufenden Fenster und der letzte abgeschlossene Wert
static atomic_uint_fast32_t busy_window_us;
static atomic_uint_fast64_t busy_window_start_us;
static atomic_uint_fast32_t busy_permille;

/**
 * Schreibt die Luftzeit eines Rahmens in das laufende Messfenster und schließt es nach 100 ms ab.
 *
 * Gezählt wird nur, was über der Schwelle der Norm liegt. Erfasst wird damit allein die Zeit
 * erfolgreich demodulierter Rahmen – Kollisionen und fremde Systeme fehlen, die Schätzung liegt
 * also immer unter der echten Auslastung.
 */
static void account_channel_busy(uint64_t now_us, int rssi_dbm, size_t length)
{
    uint64_t start = atomic_load(&busy_window_start_us);
    if (start == 0) {
        atomic_store(&busy_window_start_us, now_us);
        start = now_us;
    }
    if (now_us - start >= BUSY_WINDOW_US) {
        const uint32_t used = (uint32_t)atomic_exchange(&busy_window_us, 0);
        atomic_store(&busy_permille, used > BUSY_WINDOW_US ? 1000 : used * 1000 / BUSY_WINDOW_US);
        atomic_store(&busy_window_start_us, now_us);
    }
    if (rssi_dbm > BUSY_THRESHOLD_DBM) {
        // Der Rahmen kommt ohne FCS; für die Luftzeit zählt sie mit
        atomic_fetch_add(&busy_window_us, air_time_us(length + 4, AIR_BITS_PER_SYMBOL_QPSK_HALF));
    }
}

static void on_frame(void* buffer, wifi_promiscuous_pkt_type_t type)
{
    if (type != WIFI_PKT_DATA) {
        return;
    }
    const wifi_promiscuous_pkt_t* packet = buffer;
    atomic_fetch_add(&frames_seen, 1);
    // rx_state != 0: gestört empfangen
    if (packet->rx_ctrl.rx_state != 0) {
        atomic_fetch_add(&rx_errors, 1);
        return;
    }
    // MPDU ohne FCS
    const size_t length = packet->rx_ctrl.dump_len;
    if (length < MINIMUM_FRAME_SIZE || length > USB_MAX_FRAME_SIZE) {
        atomic_fetch_add(&bad_length, 1);
        return;
    }
    // ITS-G5 sendet an Broadcast (Adresse 1)
    static const uint8_t broadcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    if (memcmp(&packet->payload[4], broadcast, sizeof(broadcast)) != 0) {
        atomic_fetch_add(&not_broadcast, 1);
        return;
    }
    atomic_fetch_add(&received, 1);
    // Eigene Uhr wie im Status, nicht der 32-Bit-Zeitstempel des WLAN
    const uint64_t now_us = (uint64_t)esp_timer_get_time();
    account_channel_busy(now_us, packet->rx_ctrl.rssi, length);
    usb_link_submit_frame(now_us, (int8_t)packet->rx_ctrl.rssi, packet->payload, length);
}

static esp_err_t switch_to_11p(void)
{
#if CONFIG_PEDALFUNK_TX_DIAGNOSE_CHANFREQ
    /*
     * Diagnose (docs/senden.md): Frequenz über phy_set_chanfreq statt phy_change_channel, und der
     * Sendepfad wird ausdrücklich eingeschaltet. phy_change_channel stellt nachweislich nur den
     * Empfänger um; esp-sdr nutzt für den C5 die andere Funktion.
     */
    phy_11p_set(1, CONFIG_PEDALFUNK_PHY_11P_ARG);
    const esp_err_t chanfreq_error = esp_wifi_set_channel((uint8_t)((frequency - 5000) / 5),
                                                          WIFI_SECOND_CHAN_NONE);
    phy_set_chanfreq((unsigned)frequency, 0);
    // Reihenfolge wie bei esp-sdr; der Sendepfad kommt hinzu, wo sie ihn abschalten
    phy_pbus_workmode();
    // Die beiden Kalibrierwerte sind unbekannt; 0 ist eine Annahme, nicht ein abgeleiteter Wert
    phy_pbus_xpd_tx_on(0, 0);
    phy_pbus_xpd_rx_on(1);
    phy_set_rxclk_en(1);
    return chanfreq_error;
#elif CONFIG_PEDALFUNK_TX_DIAGNOSE_PLAIN_CHANNEL
    /*
     * Diagnose (docs/senden.md): 11p an, aber die Frequenz über den regulären Weg. Kanal 165 ist
     * 5825 MHz. phy_change_channel bleibt ganz aus – sie stellt nachweislich nur den Empfänger um.
     */
    phy_11p_set(1, CONFIG_PEDALFUNK_PHY_11P_ARG);
    return esp_wifi_set_channel((uint8_t)((frequency - 5000) / 5), WIFI_SECOND_CHAN_NONE);
#elif CONFIG_PEDALFUNK_TX_DIAGNOSE_NO_11P
    /*
     * Diagnose (docs/senden.md): Die 11p-Umschaltung bleibt ganz aus, auch hier. Sie nur im
     * Sendeteil zu überspringen genügte nicht – radio_start() hatte die PHY vorher längst
     * umgestellt, und der erste Versuch ohne 11p war deshalb keiner.
     */
    return esp_wifi_set_channel((uint8_t)((frequency - 5000) / 5), WIFI_SECOND_CHAN_NONE);
#else
    phy_11p_set(1, CONFIG_PEDALFUNK_PHY_11P_ARG);
    /*
     * Der Weg richtet sich nach der Frequenz, nicht nach einer Bauoption: Kennt der Treiber sie als
     * WLAN-Kanal, geht es direkt – und nur so sendet er auch (docs/senden.md, Befund 2026-11-09).
     * 5825 MHz ist Kanal 165. Der ITS-Kanal 5900 MHz liegt außerhalb des Rasters; dort bleibt der
     * Umweg über einen Kanal, den der Treiber annimmt, und das direkte Umstimmen der PHY. Zum
     * Empfangen genügt das nachweislich, gesendet wird auf dem ITS-Kanal ohnehin nicht.
     *
     * Abgefragt wird nicht die Kanalliste, sondern der Treiber selbst: Nimmt er den Kanal, ist er
     * gültig und von der Länderkennung freigegeben. Das ist robuster als eine nachgebaute Tabelle.
     */
    if (frequency >= LOWEST_REGULAR_MHZ && frequency <= HIGHEST_REGULAR_MHZ) {
        const uint8_t channel = (uint8_t)((frequency - 5000) / 5);
        if (esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE) == ESP_OK) {
            /*
             * Hier **kein** zweiter phy_11p_set(): Mit dem Argument 0 schaltet er das Senden ab
             * (Befund 2026-11-08). Ein Versuch am 2026-11-09 tat es trotzdem, weil der ESP auf
             * Kanal 165 fremdes 20-MHz-WLAN mitlas und das nach 20 MHz Sendebandbreite aussah –
             * der Schluss war falsch. Sende- und Empfangspfad sind getrennt konfiguriert: Der
             * Empfänger liegt nach dem Treiberaufruf auf 20 MHz, der Sender bleibt bei 10, und
             * genau diese Rahmen hat der Pi am Nachmittag zu 194 von 195 empfangen.
             */
            return ESP_OK;
        }
    }
    const esp_err_t error = esp_wifi_set_channel(NEARBY_WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);
    phy_change_channel(frequency, 1, 0, 0);
    return error;
#endif
}

uint16_t radio_mode_frequency(radio_mode_t requested)
{
    return requested == RADIO_MODE_TX_TEST ? (uint16_t)CONFIG_PEDALFUNK_TEST_FREQUENCY_MHZ
                                           : (uint16_t)CONFIG_PEDALFUNK_FREQUENCY_MHZ;
}

radio_mode_t radio_mode(void)
{
    return (radio_mode_t)atomic_load(&mode);
}

uint16_t radio_frequency(void)
{
    return frequency;
}

esp_err_t radio_set_mode(radio_mode_t requested)
{
    if (requested != RADIO_MODE_NORMAL && requested != RADIO_MODE_TX_TEST) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint16_t wanted = radio_mode_frequency(requested);
    if (requested == radio_mode() && wanted == frequency) {
        return ESP_OK;
    }
    const uint16_t previous = frequency;
    frequency = wanted;
    const esp_err_t error = switch_to_11p();
    if (error != ESP_OK) {
        // Zurück auf die alte Frequenz, damit der Empfang nicht auf einer halben Umstellung endet
        frequency = previous;
        if (switch_to_11p() != ESP_OK) {
            ESP_LOGE(TAG, "Umschalten auf %u MHz fehlgeschlagen, Rückweg auch", wanted);
        }
        return error;
    }
    atomic_store(&mode, requested);
    ESP_LOGI(TAG, "Betriebsart %s, %u MHz",
             requested == RADIO_MODE_TX_TEST ? "TX-Test" : "normal", wanted);
    return ESP_OK;
}

esp_err_t radio_start(void)
{
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&config), TAG, "WLAN nicht initialisiert");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "Speicher");
// Der Bandmodus steht in radio_tx_start(), hinter der Länderkennung
    // Weder Station noch Access Point: Der Treiber sendet nichts von sich aus
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_NULL), TAG, "Modus");

    const wifi_promiscuous_filter_t filter = { .filter_mask = WIFI_PROMIS_FILTER_MASK_DATA };
    ESP_RETURN_ON_ERROR(esp_wifi_set_promiscuous_filter(&filter), TAG, "Filter");
    ESP_RETURN_ON_ERROR(esp_wifi_set_promiscuous_rx_cb(on_frame), TAG, "Rückruf");
    ESP_RETURN_ON_ERROR(esp_wifi_set_promiscuous(true), TAG, "Promiscuous");

    frequency = radio_mode_frequency(RADIO_MODE_NORMAL);
    ESP_RETURN_ON_ERROR(switch_to_11p(), TAG, "Kanal");

    atomic_store(&ready, true);
    ESP_LOGI(TAG, "802.11p auf %u MHz, nur Empfang", frequency);
    return ESP_OK;
}

bool radio_ready(void)
{
    return atomic_load(&ready);
}

uint32_t radio_received_frames(void)
{
    return (uint32_t)atomic_load(&received);
}

void radio_reapply(void)
{
    if (!atomic_load(&ready)) {
        return;
    }
    if (switch_to_11p() != ESP_OK) {
        ESP_LOGW(TAG, "802.11p nicht erneut gesetzt");
        return;
    }
    atomic_fetch_add(&phy_reapplied, 1);
}

esp_err_t radio_restore_receive(void)
{
    const wifi_promiscuous_filter_t filter = { .filter_mask = WIFI_PROMIS_FILTER_MASK_DATA };
    ESP_RETURN_ON_ERROR(esp_wifi_set_promiscuous_filter(&filter), TAG, "Filter");
    ESP_RETURN_ON_ERROR(esp_wifi_set_promiscuous_rx_cb(on_frame), TAG, "Rückruf");
    ESP_RETURN_ON_ERROR(esp_wifi_set_promiscuous(true), TAG, "Promiscuous");
    return switch_to_11p();
}

uint16_t radio_channel_busy_permille(void)
{
    return (uint16_t)atomic_load(&busy_permille);
}

void radio_diagnostics(usb_status_diagnostics_t* diagnostics)
{
    diagnostics->frames_seen = (uint32_t)atomic_load(&frames_seen);
    diagnostics->rx_errors = (uint32_t)atomic_load(&rx_errors);
    diagnostics->not_broadcast = (uint32_t)atomic_load(&not_broadcast);
    diagnostics->bad_length = (uint32_t)atomic_load(&bad_length);
    diagnostics->phy_reapplied = (uint32_t)atomic_load(&phy_reapplied);
}
