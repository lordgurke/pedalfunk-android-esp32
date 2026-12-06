// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "dot11_frame.hpp"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace citsbike
{

/*
 * USB-Protokoll zwischen ESP32-Empfänger und Smartphone bzw. its-rx (docs/esp32.md):
 * Datensätze aus Typ (1 Byte), Nutzlast und CRC-32 (LE), einzeln COBS-kodiert und mit 0x00 abgeschlossen.
 * Zahlen in der Nutzlast sind little-endian.
 */

constexpr std::uint8_t usbProtocolVersion = 1;

enum class UsbRecordType : std::uint8_t
{
    frame = 0x01,
    status = 0x02,
    // 0x10: reserviert für ein GNSS am ESP – bislang unbenutzt
    position = 0x11,
    // 0x12–0x1F: reserviert für GNSS und PPS
    /*
     * Ab 0x80 läuft es in die andere Richtung, von der App zum ESP. Das hohe Bit trennt die
     * Richtungen, damit beide Seiten dieselbe Rahmung benutzen können und ein Mitschnitt
     * erkennbar hält, was gesendet wurde.
     */
    txFrame = 0x81,
    txControl = 0x82,
    mode = 0x83,
};

// Kopf eines Frame-Datensatzes: ESP-Zeit (u64), RSSI (i8), Flags (u8)
constexpr std::size_t usbFrameHeaderSize = 10;
constexpr std::size_t usbStatusSize = 27;
// Pflichtteil eines Positionsdatensatzes; ältere Mitschnitte haben genau diese Länge
constexpr std::size_t usbPositionSize = 34;
// Angehängt: Drehrate (i16) und Flags (u8)
constexpr std::size_t usbPositionMotionSize = 3;
// Fassung 3, angehängt: Längsbeschleunigung (i16)
constexpr std::size_t usbPositionAccelerationSize = 2;
// Angehängte Diagnosezähler (Firmware ab 0.2): fünf u32
constexpr std::size_t usbStatusDiagnosticsSize = 20;
// Angehängte Verträglichkeitsangabe (Firmware ab 0.3): ein u32
constexpr std::size_t usbStatusCompatibilitySize = 4;
// Angehängter Sendeteil (Firmware ab 0.5): zwei u8, ein u16 und sechs u32
constexpr std::size_t usbStatusTransmitSize = 32;
// Angehängte Betriebsart (Firmware ab 0.6): zwei u8 und zwei u16
constexpr std::size_t usbStatusModeSize = 6;
// Angehängte Sendefehler (Firmware ab 0.6.1): zwei u16
constexpr std::size_t usbStatusSendErrorSize = 4;
// Angehängte Sendebestätigungen (Firmware ab 0.6.2): zwei u32
constexpr std::size_t usbStatusTxDoneSize = 8;
// Flags im Modusblock
constexpr std::uint8_t usbModeFlagSwitchable = 0x01;
constexpr std::uint8_t usbModeFlagCanTransmit = 0x02;
// Typ, Kopf, größter zulässiger 802.11-Frame, CRC – längere Datensätze verwirft der Dekoder
constexpr std::size_t maximumUsbRecordSize = 1 + usbFrameHeaderSize + maximumDot11FrameSize + 4;

/**
 * Ein empfangener 802.11-Frame
 */
struct UsbFrameRecord
{
    // Empfangszeit auf der Uhr des ESP (µs seit dessen Start)
    std::uint64_t espTimeMicros = 0;
    std::int8_t rssiDbm = 0;
    // Der Frame endet mit der FCS
    bool hasFcs = false;
    std::vector<std::uint8_t> frame;

    bool operator==(const UsbFrameRecord&) const = default;
};

/**
 * Was der Funk des ESP sieht – unterscheidet "taub" von "niemand sendet"
 */
struct UsbStatusDiagnostics
{
    // Alle Datenframes, die der Funk meldet, vor jeder Prüfung
    std::uint32_t framesSeen = 0;
    // Davon gestört empfangen (rx_state != 0)
    std::uint32_t rxErrors = 0;
    // Fehlerfrei, aber nicht an Broadcast
    std::uint32_t notBroadcast = 0;
    // Zu kurz oder zu lang
    std::uint32_t badLength = 0;
    // Wie oft die Firmware die 802.11p-Einstellung erneut gesetzt hat
    std::uint32_t phyReapplied = 0;

    bool operator==(const UsbStatusDiagnostics&) const = default;
};

/**
 * Was der Sendeteil des ESP tut – nur von einer Firmware, die senden kann.
 *
 * Die Ablehnungszähler sind der Beleg, dass die Grenzen in der Firmware greifen und nicht
 * bloß in der App: Was hier gezählt wird, ist nicht über die Luft gegangen.
 */
struct UsbStatusTransmit
{
    // Diese Firmware ist überhaupt zum Senden gebaut
    bool capable = false;
    // Senden ist gerade freigegeben
    bool enabled = false;
    /*
     * Geschätzte Kanalauslastung in Promille. Eine Schätzung aus den Luftzeiten der empfangenen
     * Rahmen – sie unterschätzt die echte CBR systematisch und ist kein Konformitätsnachweis
     * (docs/senden.md).
     */
    std::uint16_t channelBusyPermille = 0;
    std::uint32_t framesSent = 0;
    // Der Treiber hat die Sendeanforderung abgelehnt
    std::uint32_t sendErrors = 0;
    // Abgelehnt, weil Senden nicht freigegeben ist
    std::uint32_t rejectedDisabled = 0;
    // Abgelehnt, weil der Mindestabstand (Toff) noch nicht um war
    std::uint32_t rejectedTooSoon = 0;
    // Abgelehnt, weil der Duty Cycle sonst überschritten würde
    std::uint32_t rejectedDutyCycle = 0;
    // Abgelehnt, weil der Rahmen zu lang war (Ton über der Grenze)
    std::uint32_t rejectedLength = 0;
    /*
     * Was der Treiber bei der Bandumstellung angenommen hat (docs/senden.md). Ohne diese Angaben
     * war nicht zu unterscheiden, ob er den Wunsch ablehnt oder annimmt und der Sender aus einem
     * anderen Grund schweigt – die Konsole des ESP ist am Board nicht herausgeführt.
     */
    // 1 = nur 2,4 GHz, 2 = nur 5 GHz, 3 = gemischt, 0 = nicht abgefragt
    std::uint8_t bandMode = 0;
    // Bitmaske der Standards, etwa 0x10 für 802.11a
    std::uint8_t bandProtocol = 0;
    // Bit 0 Bandmodus, Bit 1 Protokoll, Bit 2 Bandbreite abgelehnt
    std::uint8_t bandErrors = 0;
    // Untere acht Bit von esp_err_t des abgelehnten Aufrufs, etwa 0x06 für ESP_ERR_NOT_SUPPORTED
    std::uint8_t bandErrorCode = 0;

    bool operator==(const UsbStatusTransmit&) const = default;
};

/**
 * Betriebsart des Funks: Normalbetrieb auf dem ITS-Kanal oder TX-Testmodus im SRD-Band.
 *
 * Umgeschaltet wird zur Laufzeit über den Rückkanal, damit unterwegs entschieden werden kann, ob
 * echte Fahrzeuge gehört oder eigene Rahmen gesendet werden (docs/senden.md).
 */
enum class UsbRadioMode : std::uint8_t
{
    Normal = 0,
    TxTest = 1,
};

/**
 * Was die Firmware an Betriebsarten kann und welche gerade läuft
 */
struct UsbStatusMode
{
    UsbRadioMode mode = UsbRadioMode::Normal;
    // Die Firmware kann die Betriebsart zur Laufzeit wechseln
    bool switchable = false;
    // Im TX-Testmodus kann sie auch senden; eine reine Empfangsfirmware wechselt nur die Frequenz
    bool canTransmit = false;
    std::uint16_t normalMhz = 0;
    std::uint16_t testMhz = 0;

    bool operator==(const UsbStatusMode&) const = default;
};

/**
 * Warum der Treiber Rahmen abgelehnt hat: esp_err_t, untere 16 Bit, 0 = keiner.
 *
 * Der Zähler sendErrors sagt nur, dass es passiert; die Konsole mit dem Klartext ist am Board
 * nicht herausgeführt (docs/senden.md).
 */
struct UsbStatusSendError
{
    // Der erste Fehler seit dem Start sagt, warum es losging
    std::uint16_t first = 0;
    // Der letzte, was gerade los ist
    std::uint16_t last = 0;

    bool operator==(const UsbStatusSendError&) const = default;
};

/**
 * Was der Treiber nach dem Sendeversuch zurückmeldet.
 *
 * framesSent zählt nur die angenommenen Rahmen. Erst hier steht, ob die MAC sie als gesendet führt
 * oder aufgegeben hat (docs/senden.md).
 */
struct UsbStatusTxDone
{
    std::uint32_t success = 0;
    std::uint32_t failed = 0;

    bool operator==(const UsbStatusTxDone&) const = default;
};

/**
 * Lebenszeichen des ESP, jede Sekunde
 */
struct UsbStatusRecord
{
    std::uint8_t protocolVersion = usbProtocolVersion;
    std::uint8_t firmwareMajor = 0;
    std::uint8_t firmwareMinor = 0;
    std::uint8_t firmwarePatch = 0;
    std::uint16_t channelMhz = 0;
    // Funk auf 802.11p umgeschaltet und im Empfang
    bool radioReady = false;
    std::uint32_t receivedFrames = 0;
    // Verworfen, weil die Warteschlange zur USB-Seite voll war
    std::uint32_t queueFull = 0;
    // Verworfen, weil USB nicht abgenommen hat
    std::uint32_t usbFull = 0;
    std::uint64_t espTimeMicros = 0;
    // Nur von Firmware ab 0.2
    std::optional<UsbStatusDiagnostics> diagnostics;
    /*
     * Kleinster versionCode der Android-App, der mit dieser Firmware zusammenarbeitet; nur von
     * Firmware ab 0.3. Wer das Feld nicht bekommt, weiß über die Verträglichkeit nichts und läuft
     * weiter – eine ältere Firmware ist kein Fehler.
     */
    std::optional<std::uint32_t> minimumAppVersionCode;
    /*
     * Nur von Firmware ab 0.5. Fehlt der Teil, kann die Firmware nicht senden – eine ältere
     * Firmware ist kein Fehler, sie ist nur eine reine Empfangsfirmware.
     */
    std::optional<UsbStatusTransmit> transmit;
    /*
     * Nur von Firmware ab 0.6. Fehlt der Teil, kennt die Firmware keine Betriebsarten und läuft
     * fest auf der gebauten Frequenz – wieder kein Fehler, nur eine ältere Firmware.
     */
    std::optional<UsbStatusMode> mode;
    // Nur von Firmware ab 0.6.1
    std::optional<UsbStatusSendError> sendError;
    // Nur von Firmware ab 0.6.2
    std::optional<UsbStatusTxDone> txDone;

    bool operator==(const UsbStatusRecord&) const = default;
};

/**
 * Position dessen, der den Strom mitschneidet – nicht vom ESP, sondern von der App eingestreut
 * (docs/esp32.md, Typ 0x11). Damit ist ein Mitschnitt für sich auswertbar und beim Abspielen
 * nachfahrbar. Ein GNSS am ESP würde Typ 0x10 benutzen und bleibt davon unterscheidbar.
 */
struct UsbPositionRecord
{
    // µs auf der Uhr des Schreibers, gleiche Basis wie die Blockzeiten des Mitschnitts
    std::uint64_t writerTimeMicros = 0;
    double latitudeDeg = 0.0;
    double longitudeDeg = 0.0;
    std::optional<double> altitudeMeters;
    std::optional<double> speedMps;
    std::optional<double> headingDeg;
    std::optional<double> accuracyMeters;
    // Uhrzeit zum Gültigkeitszeitpunkt (ms seit 1970), aus der GNSS-gestellten Uhr des Schreibers
    std::optional<std::int64_t> clockTimeMs;
    /*
     * Drehrate um die Hochachse, positiv = nach links (wie ETSI YawRate). Sie geht in die
     * Vorausberechnung der eigenen Bahn ein, gehört also in den Mitschnitt – ohne sie ist eine
     * Wiedergabe nicht dieselbe Lage wie unterwegs. Nur von Schreibern ab Fassung 2 des Datensatzes.
     */
    std::optional<double> yawRateDegPerSec;
    // Der Kurs gilt auch im Stand (Sensorfusion), nicht nur aus der Bewegung
    bool headingTrusted = false;
    /*
     * Längsbeschleunigung in m/s², negativ = bremst, so wie die App sie zu dieser Meldung an die Engine gab
     * (Accelerometer, erst nach Bestätigung durch GNSS). Gilt zum Zeitpunkt des Schreibens, nicht zum
     * Gültigkeitszeitpunkt der Position. Nur von Schreibern ab Fassung 3 des Datensatzes.
     */
    std::optional<double> accelerationMps2;

    bool operator==(const UsbPositionRecord&) const = default;
};

/**
 * Ein 802.11-Rahmen, den die App zum Senden an den ESP gibt (Typ 0x81).
 *
 * Ohne Kopf: Der ESP soll so wenig wie möglich damit tun müssen, und die Zeit steht schon in den
 * Blockzeiten des Mitschnitts. Die FCS ergänzt die Funkschnittstelle selbst.
 */
struct UsbTxFrameRecord
{
    std::vector<std::uint8_t> frame;

    bool operator==(const UsbTxFrameRecord&) const = default;
};

/**
 * Sendeerlaubnis von der App an den ESP (Typ 0x82).
 *
 * Nach dem Start des ESP ist Senden gesperrt. Ohne diesen Datensatz geht nichts über die Luft,
 * auch wenn die Firmware es könnte.
 */
struct UsbTxControlRecord
{
    bool enabled = false;

    bool operator==(const UsbTxControlRecord&) const = default;
};

/**
 * Betriebsart von der App an den ESP (Typ 0x83).
 *
 * Nach dem Start läuft der Normalbetrieb auf dem ITS-Kanal. Im TX-Testmodus gibt eine
 * Sendefirmware das Senden gleich mit frei – der Modus ist der Schalter.
 */
struct UsbModeRecord
{
    UsbRadioMode mode = UsbRadioMode::Normal;

    bool operator==(const UsbModeRecord&) const = default;
};

using UsbRecord = std::variant<UsbFrameRecord, UsbStatusRecord, UsbPositionRecord, UsbTxFrameRecord,
                               UsbTxControlRecord, UsbModeRecord>;

struct UsbStreamStatistics
{
    std::uint64_t records = 0;
    std::uint64_t cobsErrors = 0;
    std::uint64_t crcErrors = 0;
    // Länger als maximumUsbRecordSize (auch Text ohne Trennzeichen, z.B. Bootmeldungen)
    std::uint64_t oversized = 0;
    // Nutzlast zu kurz für den Typ
    std::uint64_t malformed = 0;
    // Unbekannter oder reservierter Typ (neuere Firmware)
    std::uint64_t unknownType = 0;
};

/**
 * COBS (Consistent Overhead Byte Stuffing), ohne abschließendes 0x00
 */
std::vector<std::uint8_t> cobsEncode(std::span<const std::uint8_t> data);

/**
 * @param encoded ohne abschließendes 0x00
 * @return nullopt bei ungültiger Kodierung
 */
std::optional<std::vector<std::uint8_t>> cobsDecode(std::span<const std::uint8_t> encoded);

/**
 * Datensatz für die Leitung: COBS(Typ | Nutzlast | CRC-32) und 0x00
 */
std::vector<std::uint8_t> encodeUsbRecord(std::uint8_t type, std::span<const std::uint8_t> payload);
std::vector<std::uint8_t> encodeUsbRecord(const UsbRecord& record);

/**
 * Zerlegt den Byte-Strom vom ESP in Datensätze. Übersteht Bruchstücke, Bootmeldungen und gestörte
 * Datensätze über Trennzeichen und CRC; was nicht passt, wird gezählt und verworfen.
 */
class UsbStreamDecoder
{
public:
    using RecordHandler = std::function<void(const UsbRecord&)>;

    explicit UsbStreamDecoder(RecordHandler handler);

    void feed(std::span<const std::uint8_t> bytes);

    const UsbStreamStatistics& statistics() const { return statistics_; }

private:
    void finishRecord();
    void dispatch(std::span<const std::uint8_t> record);

    RecordHandler handler_;
    std::vector<std::uint8_t> encoded_;
    // Zu lang: alles bis zum nächsten 0x00 verwerfen
    bool overflow_ = false;
    UsbStreamStatistics statistics_;
};

} // namespace citsbike
