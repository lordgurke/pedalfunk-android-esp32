// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <vanetza/common/runtime.hpp>

namespace citsbike
{

/**
 * Treibt Vanetzas Runtime an: im Betrieb mit der Systemzeit (TimeTrigger),
 * in der Auswertung von Mitschnitten mit den Zeitstempeln der Rahmen.
 */
class RuntimeDriver
{
public:
    virtual ~RuntimeDriver() = default;

    virtual vanetza::Runtime& runtime() = 0;

    /**
     * Runtime auf die aktuelle Zeit setzen und fällige Callbacks ausführen
     */
    virtual void schedule() = 0;
};

} // namespace citsbike
