// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

/*
 * Grenzen für das Senden, nach ETSI EN 302 571, Abschnitt 4.2.10: Ton höchstens 4 ms, Duty Cycle
 * höchstens 3 % je Sekunde, Toff mindestens 25 ms.
 *
 * Reines C ohne ESP-IDF, damit die gtest-Suite es prüfen kann. Hier fällt die Entscheidung, ob ein
 * Rahmen über die Luft darf – deshalb liegt sie nicht in der App, sondern im Gerät, und deshalb ist
 * sie testbar. Was hier abgelehnt wird, ist nicht gesendet worden.
 */

#include "air_time.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Grenzen der Norm
#define TX_MAX_ON_TIME_US 4000
#define TX_DUTY_CYCLE_WINDOW_US 1000000

/**
 * Warum ein Rahmen nicht gesendet wurde
 */
typedef enum {
    TX_ALLOWED = 0,
    // Senden ist nicht freigegeben
    TX_REJECTED_DISABLED,
    // Der Mindestabstand war noch nicht um
    TX_REJECTED_TOO_SOON,
    // Der Duty Cycle wäre überschritten worden
    TX_REJECTED_DUTY_CYCLE,
    // Ton über der Grenze, der Rahmen ist zu lang
    TX_REJECTED_LENGTH,
} tx_decision_t;

typedef struct {
    // Mindestabstand zwischen zwei Sendungen in Mikrosekunden (Toff)
    uint32_t minimum_off_time_us;
    // Obergrenze des Duty Cycle in Promille, bezogen auf eine Sekunde
    uint16_t maximum_duty_permille;
} tx_limits_config_t;

/*
 * Ringpuffer der letzten Sendungen, damit sich der Duty Cycle über ein Fenster von einer Sekunde
 * rechnen lässt. 64 Plätze reichen: Bei Toff von 25 ms passen höchstens 40 Sendungen in eine Sekunde.
 */
#define TX_HISTORY_SIZE 64

typedef struct {
    tx_limits_config_t config;
    bool enabled;
    // Beginn und Luftzeit der letzten Sendungen
    uint64_t history_time_us[TX_HISTORY_SIZE];
    uint32_t history_air_us[TX_HISTORY_SIZE];
    size_t history_next;
    size_t history_count;
    uint64_t last_send_us;
    bool has_sent;
} tx_limits_t;

/**
 * Luftzeit eines Rahmens bei QPSK 1/2 im 10-MHz-Kanal, also Ton im Sinne der Norm.
 * Gesendet wird mit dieser Rate, deshalb ist sie hier festgelegt.
 *
 * @param frame_bytes Länge der MPDU einschließlich FCS
 */
static inline uint32_t tx_air_time_us(size_t frame_bytes)
{
    return air_time_us(frame_bytes, AIR_BITS_PER_SYMBOL_QPSK_HALF);
}

void tx_limits_init(tx_limits_t* limits, const tx_limits_config_t* config);

void tx_limits_set_enabled(tx_limits_t* limits, bool enabled);

bool tx_limits_enabled(const tx_limits_t* limits);

/**
 * Darf dieser Rahmen jetzt gesendet werden?
 *
 * Verändert den Zustand nicht – wer sendet, meldet das danach mit tx_limits_record().
 *
 * @param frame_bytes Länge der MPDU einschließlich FCS
 * @param now_us Zeit auf der Uhr des Geräts
 */
tx_decision_t tx_limits_check(const tx_limits_t* limits, size_t frame_bytes, uint64_t now_us);

/**
 * Hält eine erfolgte Sendung fest, damit Toff und Duty Cycle stimmen
 */
void tx_limits_record(tx_limits_t* limits, size_t frame_bytes, uint64_t now_us);

/**
 * Anteil der Sendezeit im Fenster bis `now_us`, in Promille – für die Anzeige
 */
uint16_t tx_limits_duty_permille(const tx_limits_t* limits, uint64_t now_us);

#ifdef __cplusplus
}
#endif
