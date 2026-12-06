// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "tx_limits.h"
#include <string.h>

void tx_limits_init(tx_limits_t* limits, const tx_limits_config_t* config)
{
    memset(limits, 0, sizeof(*limits));
    limits->config = *config;
}

void tx_limits_set_enabled(tx_limits_t* limits, bool enabled)
{
    limits->enabled = enabled;
}

bool tx_limits_enabled(const tx_limits_t* limits)
{
    return limits->enabled;
}

/**
 * Summe der Luftzeiten im Fenster, das bei `now_us` endet
 */
static uint64_t air_time_in_window(const tx_limits_t* limits, uint64_t now_us)
{
    const uint64_t start = now_us > TX_DUTY_CYCLE_WINDOW_US ? now_us - TX_DUTY_CYCLE_WINDOW_US : 0;
    uint64_t total = 0;
    for (size_t iFor1 = 0; iFor1 < limits->history_count; ++iFor1) {
        if (limits->history_time_us[iFor1] >= start) {
            total += limits->history_air_us[iFor1];
        }
    }
    return total;
}

tx_decision_t tx_limits_check(const tx_limits_t* limits, size_t frame_bytes, uint64_t now_us)
{
    if (!limits->enabled) {
        return TX_REJECTED_DISABLED;
    }
    const uint32_t air_us = tx_air_time_us(frame_bytes);
    if (air_us > TX_MAX_ON_TIME_US) {
        return TX_REJECTED_LENGTH;
    }
    /*
     * Eine rückwärts laufende Uhr gilt als "noch nicht um": lieber nicht senden als die Grenzen
     * verlieren. Die Uhr des ESP läuft monoton, der Fall sollte nicht auftreten.
     */
    if (limits->has_sent && (now_us < limits->last_send_us
                             || now_us - limits->last_send_us < limits->config.minimum_off_time_us)) {
        return TX_REJECTED_TOO_SOON;
    }
    const uint64_t window = air_time_in_window(limits, now_us) + air_us;
    /*
     * Erlaubt ist window / TX_DUTY_CYCLE_WINDOW_US <= permille / 1000. Ohne Division und ohne
     * Fließkomma: window * 1000 <= permille * Fenster. Bei 3 % sind das 30 ms je Sekunde.
     */
    if (window * 1000 > (uint64_t)limits->config.maximum_duty_permille * TX_DUTY_CYCLE_WINDOW_US) {
        return TX_REJECTED_DUTY_CYCLE;
    }
    return TX_ALLOWED;
}

void tx_limits_record(tx_limits_t* limits, size_t frame_bytes, uint64_t now_us)
{
    if (limits->history_count < TX_HISTORY_SIZE) {
        ++limits->history_count;
    }
    limits->history_time_us[limits->history_next] = now_us;
    limits->history_air_us[limits->history_next] = tx_air_time_us(frame_bytes);
    limits->history_next = (limits->history_next + 1) % TX_HISTORY_SIZE;
    limits->last_send_us = now_us;
    limits->has_sent = true;
}

uint16_t tx_limits_duty_permille(const tx_limits_t* limits, uint64_t now_us)
{
    const uint64_t total = air_time_in_window(limits, now_us);
    return (uint16_t)(total * 1000 / TX_DUTY_CYCLE_WINDOW_US);
}
