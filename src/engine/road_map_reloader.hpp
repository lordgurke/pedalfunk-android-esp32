// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "road_map_set.hpp"
#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>
#include <chrono>
#include <iostream>
#include <string>
#include <vector>

namespace citsbike
{

/**
 * Liest die Kartendateien im Betrieb neu ein: regelmäßig und auf Anstoß von außen (rescan(), in its-rx
 * auf SIGHUP = systemctl reload its-rx, in der App bei neuen Karten).
 *
 * Der regelmäßige Blick ins Verzeichnis braucht keine Absprache mit dem, der die Dateien ablegt – der darf
 * its-rx weder kennen noch ihm Signale schicken dürfen. Er kostet einen Verzeichnis-Durchlauf.
 */
class RoadMapReloader
{
public:
    /**
     * Liest sofort einmal ein.
     *
     * @param interval Abstand der regelmäßigen Durchläufe, 0 = nur auf Anstoß
     */
    RoadMapReloader(boost::asio::io_context& ioContext, RoadMapSet& maps, std::chrono::seconds interval) :
        maps_(maps), interval_(interval), timer_(ioContext)
    {
        rescan();
        std::cout << "Straßenkarte: " << maps_.fileCount() << " Datei(en), " << maps_.tileCount() << " Kacheln\n";
        schedule();
    }

    /**
     * Sofort neu einlesen (im asio-Thread aufrufen)
     */
    void rescan()
    {
        const RoadMapSet::Change change = maps_.rescan();
        if (!change.any()) {
            return;
        }
        log("geladen", change.opened);
        log("entfernt", change.closed);
        log("nicht nutzbar", change.rejected);
    }

private:
    static void log(const char* what, const std::vector<std::string>& names)
    {
        for (const std::string& name : names) {
            std::cout << "Straßenkarte " << what << ": " << name << "\n";
        }
    }

    void schedule()
    {
        if (interval_.count() <= 0) {
            return;
        }
        timer_.expires_after(interval_);
        timer_.async_wait([this](const boost::system::error_code& errorCode) {
            if (errorCode) {
                return;
            }
            rescan();
            schedule();
        });
    }

    RoadMapSet& maps_;
    std::chrono::seconds interval_;
    boost::asio::steady_timer timer_;
};

} // namespace citsbike
