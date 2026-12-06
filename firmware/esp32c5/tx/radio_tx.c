// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "radio_tx.h"
#include "radio.h"
#include "tx_limits.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <stdatomic.h>
#include <string.h>

static const char* TAG = "radio_tx";

#if CONFIG_PEDALFUNK_TX_TXCAL_DEBUG
/*
 * Undokumentiert aus libphy.a (ESP-IDF v6.1), gefunden im Disassemblat von wifiscwout() – der
 * Funktion hinter Espressifs Trägerbefehl. Dort steht sie zwischen Kanalwahl und Toneinschaltung,
 * und ohne sie bleibt die Sendekette stumm, obwohl das Enable-Bit im Register steht
 * (docs/senden.md, Befund vom 2026-11-09).
 *
 * Die Vermutung, die hier geprüft wird: Sie nimmt dem MAC die Kontrolle über den Sendepfad ab.
 * Wenn das stimmt, könnte sie ihn auch für esp_wifi_80211_tx() freischalten – dort ist er im Band
 * 5745 bis 5825 MHz nachweislich zu, obwohl der Treiber jeden Rahmen mit ESP_OK quittiert.
 *
 * **Vorsicht, falls es wirkt:** Mit abgeschalteter MAC-Kontrolle gilt esp_wifi_set_max_tx_power()
 * für diesen Pfad womöglich nicht mehr. Die Sendeleistung wäre dann unbekannt, bis sie gemessen
 * ist – der Trägertest hat gezeigt, dass der Pegel in diesem Modus aus der interpolierten
 * Kalibrierung kommt und über den Stellbereich nicht monoton ist.
 */
extern void phy_txcal_debuge_mode_new(void);
extern void phy_txcal_work_mode(void);
#endif

#if CONFIG_PEDALFUNK_TX_BAND_MODE_5G
static void band_report(wifi_interface_t interface);
void radio_tx_note_band_mode(esp_err_t error);
// Rückgabewert von esp_wifi_set_band_mode aus radio_start(), über radio_tx_note_band_mode gemeldet

#define BAND_ERROR_MODE 0x01
#define BAND_ERROR_PROTOCOL 0x02
#define BAND_ERROR_BANDWIDTH 0x04
// Der Treiber gibt keine Auskunft mehr – ein Zeichen, dass er in einem kaputten Zustand steht
#define BAND_ERROR_GET_MODE 0x08
#define BAND_ERROR_GET_PROTOCOL 0x10
// radio_restore_receive() hat nach dem Bandwechsel einen Fehler gemeldet
#define BAND_ERROR_RESTORE 0x20
// Das Interface liess sich nach dem Bandwechsel nicht neu einstellen
#define BAND_ERROR_RECONFIG 0x40
#define BAND_ERROR_CHANNEL 0x80
// Was der Treiber bei der Bandumstellung angenommen hat; über radio_tx_band_state() abfragbar
static uint8_t band_errors;
static uint8_t band_applied_mode;
static uint8_t band_applied_protocol;
static uint8_t band_error_code;
#endif

/*
 * esp_wifi_80211_tx() braucht einen gestarteten Treiber mit einem Interface. WIFI_MODE_NULL hat
 * keines, deshalb läuft der Sendeteil im Station-Modus – ohne connect und ohne scan, damit von
 * sich aus nichts rausgeht. Dass das stimmt, ist zu messen (docs/senden.md, Messung C).
 */

/**
 * Bit der Kanal-Bitmaske zur **Testfrequenz** (wifi_5g_channel_bit_t).
 *
 * Nur die Kanäle des SRD-Fensters, in dem gesendet werden darf – mehr lässt die Kconfig-Abhängigkeit
 * ohnehin nicht zu. Gesendet wird allein im TX-Testmodus, deshalb zählt hier die Testfrequenz und
 * nicht die des Normalbetriebs: Die liegt auf dem ITS-Kanal, wo nie gesendet wird.
 */
static uint32_t tx_channel_bit(void)
{
#if CONFIG_PEDALFUNK_TX_DIAGNOSE_AP && CONFIG_PEDALFUNK_TX_DIAGNOSE_CHANNEL
    switch (CONFIG_PEDALFUNK_TX_DIAGNOSE_CHANNEL) {
        case 36: return WIFI_CHANNEL_36;
        case 40: return WIFI_CHANNEL_40;
        case 100: return WIFI_CHANNEL_100;
        case 149: return WIFI_CHANNEL_149;
        case 157: return WIFI_CHANNEL_157;
        case 161: return WIFI_CHANNEL_161;
        case 165: return WIFI_CHANNEL_165;
        default: return 0;
    }
#else
    switch (CONFIG_PEDALFUNK_TEST_FREQUENCY_MHZ) {
        case 5825: return WIFI_CHANNEL_165;
        case 5845: return WIFI_CHANNEL_169;
        default: return 0;
    }
#endif
}

/**
 * Was in die Bitmaske der Länderkennung geht.
 *
 * Neben dem Sendekanal muss der Umweg-Kanal des Normalbetriebs drin sein: Der ITS-Kanal liegt
 * außerhalb des Kanalrasters, und der Treiber nimmt ihn nur über einen Kanal an, den er kennt.
 * Fehlt dessen Bit, scheitert die Rückkehr in den Normalbetrieb – gesehen am 2026-11-09 als
 * `radio_tx_start(288): Empfang`.
 */
static uint32_t country_channel_mask(void)
{
    return tx_channel_bit() | WIFI_CHANNEL_140;
}

/**
 * Kanalnummer, auf der gesendet wird
 */
static uint8_t tx_channel(void)
{
#if CONFIG_PEDALFUNK_TX_DIAGNOSE_AP && CONFIG_PEDALFUNK_TX_DIAGNOSE_CHANNEL
    return (uint8_t)CONFIG_PEDALFUNK_TX_DIAGNOSE_CHANNEL;
#else
    return (uint8_t)((CONFIG_PEDALFUNK_TEST_FREQUENCY_MHZ - 5000) / 5);
#endif
}

static tx_limits_t limits;
static SemaphoreHandle_t lock;
static atomic_bool ready;
static atomic_uint_fast32_t frames_sent;
static atomic_uint_fast32_t send_errors;
// esp_err_t des ersten und letzten abgelehnten Rahmens, 0 = keiner
static atomic_uint_fast16_t first_send_error;
static atomic_uint_fast16_t last_send_error;
// Rückmeldungen des Treibers nach dem Sendeversuch
static atomic_uint_fast32_t tx_done_success;
static atomic_uint_fast32_t tx_done_failed;
static atomic_uint_fast32_t rejected_disabled;
static atomic_uint_fast32_t rejected_too_soon;
static atomic_uint_fast32_t rejected_duty_cycle;
static atomic_uint_fast32_t rejected_length;

#if CONFIG_PEDALFUNK_TX_DIAGNOSE_RATE_MBIT > 0
static wifi_phy_rate_t diagnose_rate(void)
{
    switch (CONFIG_PEDALFUNK_TX_DIAGNOSE_RATE_MBIT) {
        case 9: return WIFI_PHY_RATE_9M;
        case 12: return WIFI_PHY_RATE_12M;
        case 18: return WIFI_PHY_RATE_18M;
        case 24: return WIFI_PHY_RATE_24M;
        case 36: return WIFI_PHY_RATE_36M;
        case 48: return WIFI_PHY_RATE_48M;
        case 54: return WIFI_PHY_RATE_54M;
        default: return WIFI_PHY_RATE_6M;
    }
}
#endif

/**
 * Rückruf des Treibers je Rahmen. Läuft in der WLAN-Task und zählt deshalb nur.
 */
static void on_tx_done(const esp_80211_tx_info_t* info)
{
    if (info != NULL && info->tx_status == WIFI_SEND_SUCCESS) {
        atomic_fetch_add(&tx_done_success, 1);
    } else {
        atomic_fetch_add(&tx_done_failed, 1);
    }
}

esp_err_t radio_tx_start(void)
{
    if (tx_channel_bit() == 0) {
        ESP_LOGE(TAG, "Für %u MHz ist kein 5-GHz-Kanal bekannt – es wird nicht gesendet",
                 (unsigned)CONFIG_PEDALFUNK_TEST_FREQUENCY_MHZ);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (lock == NULL) {
        lock = xSemaphoreCreateMutex();
        if (lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    const tx_limits_config_t config = {
        .minimum_off_time_us = (uint32_t)CONFIG_PEDALFUNK_TX_MIN_OFF_MS * 1000,
        .maximum_duty_permille = (uint16_t)CONFIG_PEDALFUNK_TX_MAX_DUTY_PERMILLE,
    };
    tx_limits_init(&limits, &config);
    // Senden bleibt gesperrt, bis das Smartphone es freigibt
    tx_limits_set_enabled(&limits, false);

    /*
     * Ohne das sendet der Treiber nicht: Die Kanäle, auf denen gesendet werden darf, kommen aus
     * einer Regulierungstabelle, und 5725 bis 5875 MHz ist in Europa kein WLAN-Band – die Tabelle
     * kennt den Kanal also nicht. Beim Empfang greift sie nicht, deshalb fiel es erst beim Senden
     * auf (docs/senden.md, Befund 2026-11-08).
     *
     * Mit WIFI_COUNTRY_POLICY_MANUAL gilt die Bitmaske statt der Tabelle. Das ist zulässig, weil
     * hier nicht als WLAN gesendet wird, sondern als SRD: 5725 bis 5875 MHz darf jedermann mit
     * 25 mW EIRP nutzen, und wir liegen mit 2 dBm weit darunter. Die Grenzen, die wirklich gelten,
     * erzwingt tx_limits.c.
     */
    wifi_country_t country = { 0 };
    // Zwei Zeichen ohne Null; das dritte Byte ist durch die Initialisierung schon null
    memcpy(country.cc, CONFIG_PEDALFUNK_TX_COUNTRY, 2);
    country.schan = 1;
    country.nchan = 13;
#if CONFIG_PEDALFUNK_TX_COUNTRY_AUTO
    // Kanaltabelle des Landes; die Bitmaske bleibt dann ohne Wirkung
    country.policy = WIFI_COUNTRY_POLICY_AUTO;
#else
    country.policy = WIFI_COUNTRY_POLICY_MANUAL;
    country.wifi_5g_channel_mask = country_channel_mask();
#endif
    ESP_RETURN_ON_ERROR(esp_wifi_set_country(&country), TAG, "Länderkennung");

// Der Bandmodus steht hinter esp_wifi_start(), siehe unten

    // Was der Treiber daraus gemacht hat – der Rückgabewert allein sagt es nicht
    wifi_country_t applied = { 0 };
    if (esp_wifi_get_country(&applied) == ESP_OK) {
        ESP_LOGI(TAG, "Länderkennung %.2s, Politik %d, 5-GHz-Maske 0x%08x",
                 applied.cc, (int)applied.policy, (unsigned)applied.wifi_5g_channel_mask);
    }

#if CONFIG_PEDALFUNK_TX_DIAGNOSE_AP
    /*
     * Diagnose (docs/senden.md): Ein Access Point sendet von sich aus Beacons. Sind die im
     * Spektrum zu sehen, arbeitet der Sendeweg, und die Ursache lag am Station-Modus ohne
     * Verbindung. Für den Betrieb unbrauchbar – unaufgefordertes Senden ist nicht gewollt.
     */
    wifi_config_t ap_config = { 0 };
    const char* ap_name = "pedalfunk-diagnose";
    strncpy((char*)ap_config.ap.ssid, ap_name, sizeof(ap_config.ap.ssid) - 1);
    ap_config.ap.ssid_len = (uint8_t)strlen(ap_name);
    ap_config.ap.channel = tx_channel();
    ap_config.ap.max_connection = 1;
    ap_config.ap.authmode = WIFI_AUTH_OPEN;
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_AP), TAG, "Modus");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &ap_config), TAG, "AP-Konfiguration");
#if CONFIG_PEDALFUNK_TX_BAND_MODE_5G
    // 802.11a ist der OFDM-Standard des 5-GHz-Bands; 10 MHz kennt die API nicht, das macht phy_11p_set
    if (esp_wifi_set_protocol(WIFI_IF_AP, WIFI_PROTOCOL_11A) != ESP_OK) {
        band_errors |= BAND_ERROR_PROTOCOL;
    }
    if (esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW20) != ESP_OK) {
        band_errors |= BAND_ERROR_BANDWIDTH;
    }
    band_report(WIFI_IF_AP);
#endif
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "Start");
    ESP_LOGW(TAG, "DIAGNOSE: Access Point auf Kanal %u, sendet Beacons", (unsigned)ap_config.ap.channel);
#else
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "Modus");
#if CONFIG_PEDALFUNK_TX_BAND_MODE_5G
    // 802.11a ist der OFDM-Standard des 5-GHz-Bands; 10 MHz kennt die API nicht, das macht phy_11p_set
    if (esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11A) != ESP_OK) {
        band_errors |= BAND_ERROR_PROTOCOL;
    }
    if (esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW20) != ESP_OK) {
        band_errors |= BAND_ERROR_BANDWIDTH;
    }
    band_report(WIFI_IF_STA);
#endif
#if CONFIG_PEDALFUNK_TX_DIAGNOSE_RATE_MBIT > 0
    /*
     * Diagnose (docs/senden.md): feste Datenrate statt der Wahl des Treibers. Muss vor
     * esp_wifi_start() stehen. Die Angabe ist die 20-MHz-Rate; mit 11p geht die Hälfte über die
     * Luft. Lehnt der Treiber ab, steht sein Fehlercode
     * schon vor dem ersten Rahmen in den Sendefehlern des Status.
     */
    wifi_tx_rate_config_t rate_config = { .phymode = WIFI_PHY_MODE_11A, .rate = diagnose_rate() };
    const esp_err_t rate_error = esp_wifi_config_80211_tx(WIFI_IF_STA, &rate_config);
    if (rate_error != ESP_OK) {
        const uint_fast16_t rate_code = (uint_fast16_t)((unsigned)rate_error & 0xFFFF);
        atomic_store(&first_send_error, rate_code);
        atomic_store(&last_send_error, rate_code);
        ESP_LOGW(TAG, "Datenrate abgelehnt: %s", esp_err_to_name(rate_error));
    }
#endif
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "Start");
#if CONFIG_PEDALFUNK_TX_DIAGNOSE_RATE_MBIT > 0
    /*
     * Vor dem Start lehnt der Treiber die Rate mit ESP_FAIL ab (gemessen 2026-12-06), entgegen
     * der Beschreibung im Kopf. Deshalb ein zweiter Versuch danach, erst mit der neuen, dann mit
     * der alten Schnittstelle. Im Status steht danach: erster Sendefehler = Ergebnis vor dem
     * Start, letzter = Ergebnis danach (0 = angenommen).
     */
    if (rate_error != ESP_OK) {
        esp_err_t late_error = esp_wifi_config_80211_tx(WIFI_IF_STA, &rate_config);
        if (late_error != ESP_OK) {
            late_error = esp_wifi_config_80211_tx_rate(WIFI_IF_STA, diagnose_rate());
        }
        atomic_store(&last_send_error, (uint_fast16_t)((unsigned)late_error & 0xFFFF));
    }
#endif
#endif
#if CONFIG_PEDALFUNK_TX_DIAGNOSE_NO_11P
    /*
     * Diagnose (docs/senden.md): gewöhnlicher 20-MHz-Kanal statt der 11p-Umschaltung. Die
     * Kanalnummer ergibt sich aus der Frequenz; 5825 MHz ist Kanal 165. Damit lässt sich trennen,
     * ob das fehlende Senden am 11p-Modus liegt oder am Sendeweg überhaupt.
     */
    const uint8_t plain_channel = tx_channel();
    ESP_RETURN_ON_ERROR(esp_wifi_set_channel(plain_channel, WIFI_SECOND_CHAN_NONE), TAG, "Kanal");
    ESP_LOGW(TAG, "DIAGNOSE: ohne 802.11p, Kanal %u (%u MHz), kein ITS-G5-Empfang",
             (unsigned)plain_channel, (unsigned)CONFIG_PEDALFUNK_TEST_FREQUENCY_MHZ);
#else

#if CONFIG_PEDALFUNK_TX_BAND_MODE_5G
    /*
     * Erst hier, und das ist der Punkt: Die Doku nennt ESP_ERR_WIFI_NOT_STARTED, und vor dem Start
     * lehnte der Treiber mit ESP_ERR_INVALID_ARG ab – dreimal, in drei Reihenfolgen, bis die
     * Banddiagnose im Status es zeigte.
     *
     * Der Bandwechsel setzt dabei den Kanal zurück: „if no channel is set for the current band, a
     * default channel will be assigned ... channel 36 for 5G band". Deshalb verschwand der Access
     * Point auf Kanal 165 beim ersten Versuch. Das folgende radio_restore_receive() setzt unseren
     * Kanal wieder, der Bandwechsel muss also davor stehen (docs/senden.md).
     */
    // Eine abgeschaltete Kconfig-Option ist nicht 0, sondern undefiniert – deshalb der Zweig
#if CONFIG_PEDALFUNK_TX_DIAGNOSE_AP
    const wifi_interface_t band_interface = WIFI_IF_AP;
#else
    const wifi_interface_t band_interface = WIFI_IF_STA;
#endif
    band_errors = 0;
    radio_tx_note_band_mode(esp_wifi_set_band_mode(WIFI_BAND_MODE_5G_ONLY));
    // 802.11a ist der OFDM-Standard des 5-GHz-Bands; im gemischten Band nimmt der Treiber das nicht an
    if (esp_wifi_set_protocol(band_interface, WIFI_PROTOCOL_11A) != ESP_OK) {
        band_errors |= BAND_ERROR_PROTOCOL;
    }
    // 10 MHz kennt die öffentliche API nicht, die stellt erst phy_11p_set ein
    if (esp_wifi_set_bandwidth(band_interface, WIFI_BW20) != ESP_OK) {
        band_errors |= BAND_ERROR_BANDWIDTH;
    }
    /*
     * Der Bandwechsel weist einen Standardkanal zu („channel 36 for 5G band") und setzt damit die
     * Einstellung des Interface zurück. Ohne diese Wiederholung sendet der Access Point danach
     * nicht mehr, obwohl alle Aufrufe ESP_OK melden – gemessen auf Kanal 36, wo er ohne Bandwechsel
     * mit Signal 77 bis 82 im Scan steht (docs/senden.md).
     */
#if CONFIG_PEDALFUNK_TX_DIAGNOSE_AP
    if (esp_wifi_set_config(WIFI_IF_AP, &ap_config) != ESP_OK) {
        band_errors |= BAND_ERROR_RECONFIG;
    }
#endif
    if (esp_wifi_set_channel((uint8_t)CONFIG_PEDALFUNK_TX_DIAGNOSE_CHANNEL, WIFI_SECOND_CHAN_NONE)
        != ESP_OK) {
        band_errors |= BAND_ERROR_CHANNEL;
    }
    band_report(band_interface);
#endif

    /*
     * esp_wifi_start() setzt Kanal und Promiscuous zurück. Ohne das Folgende hört der ESP danach
     * auf der falschen Frequenz und sendet auch dort.
     */
#if CONFIG_PEDALFUNK_TX_BAND_MODE_5G
    /*
     * Diagnose: Überlebt der Sendebetrieb die Wiederherstellung des Empfangs? Die Folge aus
     * Promiscuous und phy_change_channel ist der Verdacht, warum der Access Point nach dem
     * Bandwechsel auf keinem Kanal mehr zu finden ist (docs/senden.md).
     */
#if !CONFIG_PEDALFUNK_TX_DIAGNOSE_NO_RESTORE
    if (radio_restore_receive() != ESP_OK) {
        band_errors |= BAND_ERROR_RESTORE;
    }
    // Erneut abfragen: nun ist zu sehen, ob erst diese Folge den Treiber stumm macht
    band_report(band_interface);
#endif
#else
    ESP_RETURN_ON_ERROR(radio_restore_receive(), TAG, "Empfang");
#endif
#endif
    // In Viertel-dBm; der kleinste Wert, den der Treiber annimmt, ist 8 (2 dBm)
    ESP_RETURN_ON_ERROR(esp_wifi_set_max_tx_power((int8_t)CONFIG_PEDALFUNK_TX_POWER_QDBM), TAG, "Leistung");

    int8_t power = 0;
    if (esp_wifi_get_max_tx_power(&power) == ESP_OK) {
        ESP_LOGI(TAG, "Sendeleistung %d (Viertel-dBm), also %d,%02d dBm", power, power / 4, (power % 4) * 25);
    }
    /*
     * Ohne den Rückruf ist nicht zu unterscheiden, ob die MAC einen angenommenen Rahmen je
     * gesendet hat. Scheitert die Anmeldung, bleiben beide Zähler auf 0 – gesendet wird trotzdem.
     */
    if (esp_wifi_register_80211_tx_cb(on_tx_done) != ESP_OK) {
        ESP_LOGW(TAG, "Sendebestätigung nicht angemeldet");
    }
    atomic_store(&ready, true);
#if CONFIG_PEDALFUNK_TX_TXCAL_DEBUG
    /*
     * Zuletzt, nach allen Treiberaufrufen: esp_wifi_start() und die Wiederherstellung des Empfangs
     * fassen die PHY an und würden den Modus sonst wieder einsammeln.
     *
     * Und ausdrücklich **nach** atomic_store(&ready, true): Ein erster Versuch mit dem Aufruf
     * davor endete mit framesSent = 0 und allen Ablehnungszählern auf 0 – radio_tx_submit() bricht
     * bei !ready stumm ab, der Sendeteil war also nie bereit. Der Statusfaden lief weiter, die
     * Funktion blockiert demnach in app_main. So herum meldet der Status wenigstens, wie weit es
     * kommt.
     */
    phy_txcal_debuge_mode_new();
    ESP_LOGW(TAG, "Kalibrier-Debugmodus der PHY eingeschaltet – Sendeleistung unbestimmt");
#endif
    ESP_LOGI(TAG, "Senden vorbereitet für %u MHz; es geht erst im TX-Testmodus los",
             (unsigned)CONFIG_PEDALFUNK_TEST_FREQUENCY_MHZ);
    return ESP_OK;
}

void radio_tx_set_enabled(bool enabled)
{
    if (!atomic_load(&ready) || lock == NULL) {
        return;
    }
    if (xSemaphoreTake(lock, portMAX_DELAY) == pdTRUE) {
        tx_limits_set_enabled(&limits, enabled);
        xSemaphoreGive(lock);
    }
    ESP_LOGI(TAG, "Senden %s", enabled ? "freigegeben" : "gesperrt");
}

void radio_tx_submit(const uint8_t* frame, size_t length)
{
    if (!atomic_load(&ready) || lock == NULL || frame == NULL || length == 0) {
        return;
    }
    /*
     * Gesendet wird ausschließlich im TX-Testmodus. Das ist die eigentliche Zusicherung des
     * Sendeteils und hängt nicht daran, dass das Smartphone sich richtig verhält: Im Normalbetrieb
     * liegt der Funk auf dem ITS-Kanal, und dort darf ohne Zulassung nichts rausgehen. Gezählt
     * wird es als abgelehnt, damit es im Status sichtbar ist.
     */
    if (radio_mode() != RADIO_MODE_TX_TEST) {
        atomic_fetch_add(&rejected_disabled, 1);
        return;
    }
    if (length > USB_MAX_FRAME_SIZE) {
        atomic_fetch_add(&rejected_length, 1);
        return;
    }

    // Die FCS ergänzt der Treiber, für Ton zählt sie mit
    const size_t on_air_bytes = length + 4;
    const uint64_t now_us = (uint64_t)esp_timer_get_time();

    if (xSemaphoreTake(lock, portMAX_DELAY) != pdTRUE) {
        return;
    }
    const tx_decision_t decision = tx_limits_check(&limits, on_air_bytes, now_us);
    if (decision == TX_ALLOWED) {
        // Erst festhalten, dann senden: Ein Fehler darf die Grenzen nicht lockern
        tx_limits_record(&limits, on_air_bytes, now_us);
    }
    xSemaphoreGive(lock);

    switch (decision) {
        case TX_REJECTED_DISABLED:
            atomic_fetch_add(&rejected_disabled, 1);
            return;
        case TX_REJECTED_TOO_SOON:
            atomic_fetch_add(&rejected_too_soon, 1);
            return;
        case TX_REJECTED_DUTY_CYCLE:
            atomic_fetch_add(&rejected_duty_cycle, 1);
            return;
        case TX_REJECTED_LENGTH:
            atomic_fetch_add(&rejected_length, 1);
            return;
        case TX_ALLOWED:
            break;
    }

    // en_sys_seq = false: Die Sequenznummer steht schon im Rahmen, den das Smartphone gebaut hat
#if CONFIG_PEDALFUNK_TX_DIAGNOSE_AP
    const wifi_interface_t interface = WIFI_IF_AP;
#else
    const wifi_interface_t interface = WIFI_IF_STA;
#endif
#if CONFIG_PEDALFUNK_TX_TXCAL_PER_FRAME
    /*
     * Der Treiber greift zwischen zwei Rahmen auf die PHY zu – Empfang, Kanalauslastung,
     * Leistungsregelung im Hintergrund. Falls er den Modus dabei zurücknimmt, hilft nur, ihn
     * unmittelbar vor dem Rahmen erneut zu setzen.
     */
    phy_txcal_debuge_mode_new();
#endif
    const esp_err_t error = esp_wifi_80211_tx(interface, frame, (int)length, false);
    if (error == ESP_OK) {
        atomic_fetch_add(&frames_sent, 1);
    } else {
        atomic_fetch_add(&send_errors, 1);
        const uint_fast16_t code = (uint_fast16_t)((unsigned)error & 0xFFFF);
        uint_fast16_t none = 0;
        atomic_compare_exchange_strong(&first_send_error, &none, code);
        atomic_store(&last_send_error, code);
        ESP_LOGW(TAG, "Senden abgelehnt: %s", esp_err_to_name(error));
    }
}

void radio_tx_status(usb_status_transmit_t* status)
{
#if CONFIG_PEDALFUNK_TX_BAND_MODE_5G
    status->band_mode = band_applied_mode;
    status->band_protocol = band_applied_protocol;
    status->band_errors = band_errors;
    status->band_error_code = band_error_code;
#else
    // Ohne Bandumstellung bleibt der Block leer; 0 heißt „nicht abgefragt"
    status->band_mode = 0;
    status->band_protocol = 0;
    status->band_errors = 0;
    status->band_error_code = 0;
#endif
    status->capable = true;
    status->enabled = false;
    if (lock != NULL && xSemaphoreTake(lock, 0) == pdTRUE) {
        status->enabled = tx_limits_enabled(&limits);
        xSemaphoreGive(lock);
    }
    status->channel_busy_permille = radio_channel_busy_permille();
    status->frames_sent = (uint32_t)atomic_load(&frames_sent);
    status->send_errors = (uint32_t)atomic_load(&send_errors);
    status->rejected_disabled = (uint32_t)atomic_load(&rejected_disabled);
    status->rejected_too_soon = (uint32_t)atomic_load(&rejected_too_soon);
    status->rejected_duty_cycle = (uint32_t)atomic_load(&rejected_duty_cycle);
    status->rejected_length = (uint32_t)atomic_load(&rejected_length);
    status->first_send_error = (uint16_t)atomic_load(&first_send_error);
    status->last_send_error = (uint16_t)atomic_load(&last_send_error);
    status->tx_done_success = (uint32_t)atomic_load(&tx_done_success);
    status->tx_done_failed = (uint32_t)atomic_load(&tx_done_failed);
}

#if CONFIG_PEDALFUNK_TX_BAND_MODE_5G
/**
 * Hält fest, was der Treiber von Bandmodus und Protokoll angenommen hat
 */
static void band_report(wifi_interface_t interface)
{
    wifi_band_mode_t applied_band = 0;
    uint8_t applied_protocol = 0;
    if (esp_wifi_get_band_mode(&applied_band) == ESP_OK) {
        band_applied_mode = (uint8_t)applied_band;
    } else {
        band_errors |= BAND_ERROR_GET_MODE;
    }
    if (esp_wifi_get_protocol(interface, &applied_protocol) == ESP_OK) {
        band_applied_protocol = applied_protocol;
    } else {
        band_errors |= BAND_ERROR_GET_PROTOCOL;
    }
    ESP_LOGW(TAG, "Bandmodus %u, Protokoll 0x%02x, Fehler 0x%02x", (unsigned)band_applied_mode,
             (unsigned)band_applied_protocol, (unsigned)band_errors);
}

void radio_tx_note_band_mode(esp_err_t error)
{
    if (error != ESP_OK) {
        band_errors |= BAND_ERROR_MODE;
        band_error_code = (uint8_t)((unsigned)error & 0xFF);
    }
}
#endif
