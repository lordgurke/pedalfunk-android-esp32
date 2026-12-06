// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "usb_record.h"
#include <string.h>

// Halbbyte-Tabelle des gespiegelten Polynoms 0xEDB88320: klein und schnell genug für 40 Frames je Sekunde
static const uint32_t crc_table[16] = {
    0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
    0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C,
};

uint32_t usb_crc32(const uint8_t* data, size_t length)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t iFor1 = 0; iFor1 < length; ++iFor1) {
        crc = crc_table[(crc ^ data[iFor1]) & 0x0F] ^ (crc >> 4);
        crc = crc_table[(crc ^ (data[iFor1] >> 4)) & 0x0F] ^ (crc >> 4);
    }
    return crc ^ 0xFFFFFFFFu;
}

size_t usb_cobs_encode(const uint8_t* data, size_t length, uint8_t* output)
{
    size_t size = 1;
    size_t code_index = 0;
    uint8_t code = 1;
    for (size_t iFor1 = 0; iFor1 < length; ++iFor1) {
        if (data[iFor1] != 0) {
            output[size++] = data[iFor1];
            ++code;
        }
        if (data[iFor1] == 0 || code == 0xFF) {
            output[code_index] = code;
            code = 1;
            // Endet die Eingabe mit einem vollen Block, folgt kein weiteres Codebyte
            if (data[iFor1] != 0 && iFor1 + 1 == length) {
                return size;
            }
            code_index = size++;
        }
    }
    output[code_index] = code;
    return size;
}

static void put_little_endian(uint8_t* target, uint64_t value, size_t size)
{
    for (size_t iFor1 = 0; iFor1 < size; ++iFor1) {
        target[iFor1] = (uint8_t)(value >> (8 * iFor1));
    }
}

void usb_frame_header(uint8_t* header, uint64_t esp_time_us, int8_t rssi_dbm, bool has_fcs)
{
    put_little_endian(header, esp_time_us, 8);
    header[8] = (uint8_t)rssi_dbm;
    header[9] = has_fcs ? 0x01 : 0x00;
}

void usb_status_payload(const usb_status_t* status, uint8_t* payload)
{
    payload[0] = USB_PROTOCOL_VERSION;
    payload[1] = status->firmware_major;
    payload[2] = status->firmware_minor;
    payload[3] = status->firmware_patch;
    put_little_endian(&payload[4], status->channel_mhz, 2);
    payload[6] = status->radio_ready ? 0x01 : 0x00;
    put_little_endian(&payload[7], status->received_frames, 4);
    put_little_endian(&payload[11], status->queue_full, 4);
    put_little_endian(&payload[15], status->usb_full, 4);
    put_little_endian(&payload[19], status->esp_time_us, 8);
}

void usb_status_mode(const usb_status_t* status, uint8_t* payload)
{
    payload[0] = status->mode.mode;
    payload[1] = status->mode.flags;
    put_little_endian(&payload[2], status->mode.normal_mhz, 2);
    put_little_endian(&payload[4], status->mode.test_mhz, 2);
}

void usb_status_diagnostics(const usb_status_t* status, uint8_t* payload)
{
    const usb_status_diagnostics_t* diagnostics = &status->diagnostics;
    put_little_endian(&payload[0], diagnostics->frames_seen, 4);
    put_little_endian(&payload[4], diagnostics->rx_errors, 4);
    put_little_endian(&payload[8], diagnostics->not_broadcast, 4);
    put_little_endian(&payload[12], diagnostics->bad_length, 4);
    put_little_endian(&payload[16], diagnostics->phy_reapplied, 4);
}

void usb_status_compatibility(const usb_status_t* status, uint8_t* payload)
{
    put_little_endian(payload, status->min_app_version_code, 4);
}

void usb_status_transmit(const usb_status_t* status, uint8_t* payload)
{
    payload[0] = status->transmit.capable ? 1 : 0;
    payload[1] = status->transmit.enabled ? 1 : 0;
    put_little_endian(&payload[2], status->transmit.channel_busy_permille, 2);
    put_little_endian(&payload[4], status->transmit.frames_sent, 4);
    put_little_endian(&payload[8], status->transmit.send_errors, 4);
    put_little_endian(&payload[12], status->transmit.rejected_disabled, 4);
    put_little_endian(&payload[16], status->transmit.rejected_too_soon, 4);
    put_little_endian(&payload[20], status->transmit.rejected_duty_cycle, 4);
    put_little_endian(&payload[24], status->transmit.rejected_length, 4);
    payload[28] = status->transmit.band_mode;
    payload[29] = status->transmit.band_protocol;
    payload[30] = status->transmit.band_errors;
    payload[31] = status->transmit.band_error_code;
}

void usb_status_send_error(const usb_status_t* status, uint8_t* payload)
{
    put_little_endian(&payload[0], status->transmit.first_send_error, 2);
    put_little_endian(&payload[2], status->transmit.last_send_error, 2);
}

void usb_status_tx_done(const usb_status_t* status, uint8_t* payload)
{
    put_little_endian(&payload[0], status->transmit.tx_done_success, 4);
    put_little_endian(&payload[4], status->transmit.tx_done_failed, 4);
}

bool usb_cobs_decode(const uint8_t* encoded, size_t length, uint8_t* output, size_t* decoded)
{
    size_t read = 0;
    size_t written = 0;
    while (read < length) {
        const uint8_t code = encoded[read++];
        if (code == 0) {
            // 0x00 trennt Datensätze und darf in der Kodierung nicht vorkommen
            return false;
        }
        const size_t block = (size_t)code - 1;
        if (read + block > length) {
            return false;
        }
        for (size_t iFor1 = 0; iFor1 < block; ++iFor1) {
            output[written++] = encoded[read++];
        }
        // Ein voller Block am Ende der Eingabe trägt keine Null
        if (code != 0xFF && read < length) {
            output[written++] = 0;
        }
    }
    *decoded = written;
    return true;
}

bool usb_decode_record(const uint8_t* encoded, size_t length, uint8_t* scratch, uint8_t* type,
                       const uint8_t** payload, size_t* payload_length)
{
    size_t decoded = 0;
    if (!usb_cobs_decode(encoded, length, scratch, &decoded)) {
        return false;
    }
    // Mindestens Typ und CRC
    if (decoded < 1 + 4) {
        return false;
    }
    const size_t content = decoded - 4;
    uint32_t transmitted = 0;
    for (size_t iFor1 = 0; iFor1 < 4; ++iFor1) {
        transmitted |= (uint32_t)scratch[content + iFor1] << (8 * iFor1);
    }
    if (usb_crc32(scratch, content) != transmitted) {
        return false;
    }
    *type = scratch[0];
    *payload = &scratch[1];
    *payload_length = content - 1;
    return true;
}

size_t usb_encode_record(uint8_t type, const uint8_t* payload, size_t length, uint8_t* scratch, uint8_t* output)
{
    if (1 + length + 4 > USB_MAX_RECORD_SIZE) {
        return 0;
    }
    scratch[0] = type;
    memcpy(&scratch[1], payload, length);
    put_little_endian(&scratch[1 + length], usb_crc32(scratch, 1 + length), 4);
    const size_t size = usb_cobs_encode(scratch, 1 + length + 4, output);
    output[size] = 0x00;
    return size + 1;
}
