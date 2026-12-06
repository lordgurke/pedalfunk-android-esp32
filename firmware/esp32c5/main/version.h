// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

// Einzige Stelle der Versionsnummer; CMakeLists.txt liest sie für PROJECT_VER,
// der Android-Build für die mitgelieferte Firmware (android/app/build.gradle.kts)
#define FIRMWARE_VERSION_MAJOR 0
#define FIRMWARE_VERSION_MINOR 6
#define FIRMWARE_VERSION_PATCH 2

/*
 * Kleinster versionCode der Android-App, der mit dieser Firmware zusammenarbeitet. Die App meldet
 * sich, statt mit einer Firmware zu laufen, deren Datensätze sie nicht vollständig versteht
 * (docs/esp32.md, Typ 0x02). Nur anheben, wenn eine Änderung alte Apps wirklich ausschließt.
 */
#define FIRMWARE_MIN_APP_VERSION_CODE 1
