// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * Trägertest über den Testtongenerator der PHY, nur zur Fehlersuche (docs/senden.md).
 *
 * Alle Wege über den WLAN-Treiber und über die Rahmenschnittstelle der Zertifizierung sind
 * durchprobiert: Im Band 5745 bis 5825 MHz strahlt der C5 nichts ab, obwohl er dort fehlerfrei
 * empfängt. Offen bleibt genau eine Frage – **kann** die Hardware das Band senden, oder **will**
 * nur der Treiber nicht? Ein unmodulierter Träger entscheidet das, denn er läuft unterhalb des
 * Treibers und ohne Rahmen, Rate und Zugriffsverfahren.
 *
 * Gefahren werden drei Abschnitte, und die Reihenfolge ist der Versuchsaufbau:
 *
 *  1. Kanal 6 über Espressifs dokumentierte Trägerfunktion. Das ist die **Positivkontrolle**: Hier
 *     muss ein Träger messbar sein, sonst taugt der Messaufbau nicht und die anderen beiden
 *     Abschnitte sagen nichts. Dieselbe Lehre wie bei der Messreihe am 2026-11-08.
 *  2. Kanal 165 über dieselbe Funktion. Die Doku nennt „1~14", die Frage ist, was sie mit einem
 *     5-GHz-Kanal tut: senden, ablehnen, oder den Kanal stillschweigend ignorieren – letzteres hat
 *     die Rahmenschnittstelle nachweislich getan.
 *  3. Die Kette von Hand, mit der Frequenz in MHz über phy_set_chanfreq() statt über einen
 *     Kanalindex. Damit entfällt das Kanalraster ganz.
 *
 * Die Kette in Abschnitt 3 ist aus dem Disassemblat von wifiscwout() übernommen, der Funktion
 * hinter esp_phy_wifi_tx_tone():
 *
 *     rftest_set_chan(chan, 0);
 *     phy_txcal_debuge_mode_new();
 *     gain = phy_set_chan_interp(&phy_param[0x100], chan);
 *     phy_start_tx_tone_step(1, 0, clamp(gain + backoff + 32), 0, 0, 0);
 *
 * und zum Abschalten
 *
 *     phy_start_tx_tone_step(0, 0, 0, 0, 0, 0);
 *     phy_txcal_work_mode();
 *
 * Ein erster Versuch ohne phy_txcal_debuge_mode_new() und ohne die Interpolation blieb auf allen
 * drei Frequenzen stumm, auch auf der Positivkontrolle: Das Enable-Bit stand im Register, die
 * Sendekette lief trotzdem nicht. Die beiden Schritte sind also nicht Beiwerk.
 *
 * **Diese Firmware ist keine Betriebsfirmware.** Die Grenzprüfung aus tx_limits.c greift nicht,
 * weil die PHY selbst sendet und kein Rahmen durch den Treiber geht. Der Träger ist deshalb
 * zeitbegrenzt, abgesenkt, und nach jedem Abschnitt steht ein gleich langes Stillefenster als
 * Gegenprobe. Nur mit Dämpfungsglied oder in abgeschirmter Umgebung betreiben.
 */

#include "tone_test.h"
#include "esp_log.h"
#include "esp_phy_cert_test.h"
#include "esp_rom_sys.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char* TAG = "tone";

/*
 * Undokumentierte Funktionen aus libphy.a und librftest.a des ESP32-C5. Die Signaturen stammen aus
 * dem Disassemblat der Bibliotheken von ESP-IDF v6.1 und sind an diese Version gebunden.
 *
 * phy_start_tx_tone_step() belegt zwei Registerpaare, je eines pro Ton:
 *
 *   0x600A041C = (enable << 18) | ((-gain & 0xFF) << 10) | (step >> 2)   // Ton 1
 *   0x600A0420 = ebenso aus den Argumenten 4 bis 6                       // Ton 2
 *
 * Sind beide Enable-Argumente 0, räumt sie auf statt einzuschalten. Belegt ist die Deutung
 * doppelt: phy_meas_tone_pwr_db() ruft sie als (1, 0, backoff, 0, 0, 0), wifiscwout() ebenso, und
 * das Zurücklesen der Register nach dem Aufruf zeigt Enable und Pegel an der erwarteten Stelle.
 */
extern void phy_start_tx_tone_step(int enable1, int step1, int gain1,
                                   int enable2, int step2, int gain2);
extern void phy_set_chanfreq(unsigned mhz, unsigned mode);
extern void phy_txcal_debuge_mode_new(void);
extern void phy_txcal_work_mode(void);
extern int phy_set_chan_interp(void* parameters, unsigned short chan);
extern unsigned char phy_param[];

// Vor dem ersten Abschnitt: Zeit, die Konsole zu öffnen und die Messung zu starten
#define TONE_START_DELAY_MS 5000
// Schrittweite 0: Der Ton liegt auf dem Oszillator, also genau auf der eingestellten Frequenz
#define TONE_STEP 0
// Offset der Kalibrierung, wie in wifiscwout()
#define TONE_GAIN_OFFSET 32
// Versatz des Interpolationsfeldes in phy_param, wie in wifiscwout()
#define TONE_INTERP_OFFSET 0x100

/*
 * Registerblock des Tongenerators, aus dem Disassemblat. Zurückgelesen wird er, um den Aufruf von
 * der Wirkung zu trennen: Steht das Enable in Bit 18 und kommt trotzdem keine HF, liegt es nicht
 * am Aufruf.
 */
#define TONE_REG_CTRL 0x600A040CU
#define TONE_REG_TONE1 0x600A041CU
#define TONE_REG_ENABLE_BIT (1U << 18)

static inline uint32_t read_reg(uint32_t address)
{
    return *(volatile uint32_t*)address;
}

static void log_registers(const char* when)
{
    const uint32_t tone1 = read_reg(TONE_REG_TONE1);
    ESP_LOGW(TAG, "  Register %s: ctrl=%08lx ton1=%08lx, Enable %s, Pegel %lu", when,
             (unsigned long)read_reg(TONE_REG_CTRL), (unsigned long)tone1,
             (tone1 & TONE_REG_ENABLE_BIT) != 0 ? "gesetzt" : "aus",
             (unsigned long)((tone1 >> 10) & 0xFF));
}

/**
 * Fährt die PHY hoch, ohne dass der Treiber etwas senden kann.
 *
 * Der Tongenerator braucht eine kalibrierte PHY; den Zustand stellt der reguläre WLAN-Start her.
 * WIFI_MODE_NULL heißt dabei: kein Interface, der Treiber strahlt von sich aus nichts ab.
 */
static esp_err_t phy_up(void)
{
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t error = esp_wifi_init(&config);
    if (error != ESP_OK) {
        return error;
    }
    error = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (error != ESP_OK) {
        return error;
    }
    error = esp_wifi_set_mode(WIFI_MODE_NULL);
    if (error != ESP_OK) {
        return error;
    }
    return esp_wifi_start();
}

/**
 * Hält den Träger die konfigurierte Zeit, schaltet ab und lässt ein gleich langes Stillefenster.
 *
 * Die Marker in den Meldungen sind die Synchronisation für den Messempfänger: Das Messskript löst
 * auf „TRAEGER AN" und „TRAEGER AUS" aus, damit Träger und Stille mit derselben Einstellung
 * aufgenommen werden.
 */
static void hold_and_release(unsigned mhz, void (*stop)(void))
{
    log_registers("mit Träger");
    vTaskDelay(pdMS_TO_TICKS(CONFIG_PEDALFUNK_TONE_CARRIER_SECONDS * 1000));
    stop();
    ESP_LOGW(TAG, "%u MHz: TRAEGER AUS", mhz);
    log_registers("nach Stop");
    vTaskDelay(pdMS_TO_TICKS(CONFIG_PEDALFUNK_TONE_CARRIER_SECONDS * 1000));
    ESP_LOGW(TAG, "%u MHz: Stillefenster beendet", mhz);
}

static void stop_documented(void)
{
    esp_phy_wifi_tx_tone(0, 0, 0);
}

static void stop_manual(void)
{
    phy_start_tx_tone_step(0, 0, 0, 0, 0, 0);
    phy_txcal_work_mode();
}

/**
 * Abschnitt über Espressifs dokumentierte Trägerfunktion.
 *
 * @param chan Kanalindex, wie die Funktion ihn erwartet
 * @param mhz  Die Frequenz dieses Kanals – nur für die Meldung und die Messsynchronisation
 */
static void carrier_documented(unsigned chan, unsigned mhz)
{
    ESP_LOGW(TAG, "--- Abschnitt: esp_phy_wifi_tx_tone, Kanal %u", chan);
    ESP_LOGW(TAG, "%u MHz: TRAEGER AN, Kanal %u, Backoff %d, fuer %d s", mhz, chan,
             CONFIG_PEDALFUNK_TONE_CARRIER_BACKOFF, CONFIG_PEDALFUNK_TONE_CARRIER_SECONDS);
    esp_phy_wifi_tx_tone(1, chan, (uint32_t)CONFIG_PEDALFUNK_TONE_CARRIER_BACKOFF);
    hold_and_release(mhz, stop_documented);
}

/**
 * Abschnitt über die von Hand nachgebaute Kette, mit der Frequenz in MHz statt als Kanalindex.
 *
 * Damit fällt das Kanalraster weg: phy_set_chanfreq() nimmt die Frequenz direkt und setzt das
 * Bandflag in phy_param selbst anhand der Frequenz. Die Interpolation der Kalibrierung braucht
 * dagegen einen Kanalindex – übergeben wird der nächstliegende, denn für 5825 MHz gibt es ihn
 * (165). Liefert sie keine brauchbaren Werte, ist genau das der Befund.
 */
static void carrier_manual(unsigned mhz, unsigned chan)
{
    ESP_LOGW(TAG, "--- Abschnitt: Kette von Hand, %u MHz über phy_set_chanfreq", mhz);
    phy_set_chanfreq(mhz, CONFIG_PEDALFUNK_TONE_CHANFREQ_MODE);
    phy_txcal_debuge_mode_new();
    const int interpolated = phy_set_chan_interp(&phy_param[TONE_INTERP_OFFSET],
                                                 (unsigned short)chan);
    int level = (signed char)(interpolated + CONFIG_PEDALFUNK_TONE_CARRIER_BACKOFF
                              + TONE_GAIN_OFFSET);
    if (level < 0) {
        level = 0;
    }
    ESP_LOGW(TAG, "  Interpolation für Kanal %u: %d, Pegel daraus: %d", chan, interpolated, level);
    ESP_LOGW(TAG, "%u MHz: TRAEGER AN, von Hand, Pegel %d, fuer %d s", mhz, level,
             CONFIG_PEDALFUNK_TONE_CARRIER_SECONDS);
    phy_start_tx_tone_step(1, TONE_STEP, level, 0, 0, 0);
    hold_and_release(mhz, stop_manual);
}

#if CONFIG_PEDALFUNK_TONE_SWEEP
/*
 * Messung A aus docs/senden.md, Stufe 5: Greift die Leistungsstellung? Gefahren wird dieselbe Kette
 * von Hand, nur mit mehreren Backoff-Werten auf derselben Frequenz. Jeder Wert bekommt ein eigenes
 * Träger- und Stillefenster, damit der Messempfänger sie einzeln aufnehmen kann.
 *
 * Das Ergebnis muss über den Stellbereich monoton fallen. Bleibt es flach, wird die Leistung auf
 * diesem Weg nicht geregelt – dann ist der Träger ein Werkzeug für den Labortisch und nichts für
 * die Luft.
 */
static const int SWEEP_BACKOFF[] = { 0, 24, 48, 72, 96, 120 };

static void carrier_sweep(unsigned mhz, unsigned chan)
{
    ESP_LOGW(TAG, "--- Abschnitt: Stellbereich auf %u MHz, %u Werte", mhz,
             (unsigned)(sizeof(SWEEP_BACKOFF) / sizeof(SWEEP_BACKOFF[0])));
    for (size_t iFor1 = 0; iFor1 < sizeof(SWEEP_BACKOFF) / sizeof(SWEEP_BACKOFF[0]); ++iFor1) {
        phy_set_chanfreq(mhz, CONFIG_PEDALFUNK_TONE_CHANFREQ_MODE);
        phy_txcal_debuge_mode_new();
        const int interpolated = phy_set_chan_interp(&phy_param[TONE_INTERP_OFFSET],
                                                     (unsigned short)chan);
        int level = (signed char)(interpolated + SWEEP_BACKOFF[iFor1] + TONE_GAIN_OFFSET);
        if (level < 0) {
            level = 0;
        }
        ESP_LOGW(TAG, "%u MHz: TRAEGER AN, Backoff %d (%d dB), Pegel %d, fuer %d s", mhz,
                 SWEEP_BACKOFF[iFor1], SWEEP_BACKOFF[iFor1] / 4, level,
                 CONFIG_PEDALFUNK_TONE_CARRIER_SECONDS);
        phy_start_tx_tone_step(1, TONE_STEP, level, 0, 0, 0);
        hold_and_release(mhz, stop_manual);
    }
}
#endif

esp_err_t tone_test_run(void)
{
    ESP_LOGW(TAG, "Trägertest über die PHY: keine Betriebsfirmware, Beginn in %d ms",
             TONE_START_DELAY_MS);
    vTaskDelay(pdMS_TO_TICKS(TONE_START_DELAY_MS));

    const esp_err_t error = phy_up();
    if (error != ESP_OK) {
        // Nicht zurückkehren: Die Meldung soll auf der Konsole stehen bleiben
        for (;;) {
            ESP_LOGE(TAG, "PHY nicht bereit: %s – keine Messung möglich", esp_err_to_name(error));
            vTaskDelay(pdMS_TO_TICKS(15000));
        }
    }
    esp_phy_rftest_config(1);
    esp_phy_rftest_init();

#if CONFIG_PEDALFUNK_TONE_SWEEP
    carrier_sweep(CONFIG_PEDALFUNK_FREQUENCY_MHZ, 165);
#else
    // 1. Positivkontrolle: Ohne messbaren Träger auf Kanal 6 sagen die anderen Abschnitte nichts
    carrier_documented(6, 2437);
    // 2. Dieselbe Funktion mit einem 5-GHz-Kanal, obwohl die Doku nur 1 bis 14 nennt
    carrier_documented(165, 5825);
    // 3. Ohne Kanalraster, Frequenz direkt in MHz
    carrier_manual(CONFIG_PEDALFUNK_FREQUENCY_MHZ, 165);
#endif

    // Doppelt gesichert: Was auch schiefging, der Träger ist aus
    stop_manual();
    for (;;) {
        ESP_LOGW(TAG, "Alle Abschnitte durch, Träger aus. Auswertung: docs/senden.md");
        log_registers("am Ende");
        vTaskDelay(pdMS_TO_TICKS(15000));
    }
}
