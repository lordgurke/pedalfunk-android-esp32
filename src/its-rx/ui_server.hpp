// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>

namespace citsbike
{

struct UiServerParameters
{
    std::string listenAddress = "127.0.0.1";
    std::uint16_t listenPort = 8765;
    std::filesystem::path documentRoot = "/usr/share/its-rx/public";
};

class WebSocketSession;

/**
 * Sicht der Anwendung auf eine WebSocket-Verbindung
 */
class ClientSession
{
public:
    virtual void send(std::string message) = 0;
    virtual void setLiveUpdates(bool enabled) = 0;

    /**
     * Verbindung vom Pi selbst (Loopback) und von der eigenen Anzeige: nur solche dürfen den Pi verwalten.
     * Hinter einem Reverse-Proxy auf demselben Rechner gilt jede Verbindung als lokal.
     */
    virtual bool local() const = 0;
    virtual ~ClientSession() = default;
};

enum class Audience
{
    all,
    liveSubscribers,
    localClients,
};

struct UiServerHandlers
{
    std::function<void(ClientSession&)> onConnect;
    std::function<void(ClientSession&, std::string_view)> onMessage;
};

/**
 * Minimaler HTTP-/WebSocket-Server (Boost.Beast) für die Anzeige.
 *
 * Statische Dateien werden nur aus einer festen Whitelist ausgeliefert –
 * es gibt keinen Pfad-Durchgriff auf das Dateisystem.
 * WebSocket-Endpunkt: /ws (Server -> Client: Lage/Events/Status; Client -> Server: ego, subscribe)
 */
class UiServer
{
public:
    UiServer(boost::asio::io_context& ioContext, const UiServerParameters& parameters);

    void setHandlers(UiServerHandlers handlers) { handlers_ = std::move(handlers); }

    /**
     * Sendet eine Textnachricht an die verbundenen WebSocket-Clients
     */
    void broadcast(const std::string& message, Audience audience = Audience::all);

    std::size_t clientCount() const { return sessions_.size(); }

    // Intern von den Sessions genutzt
    void registerSession(const std::shared_ptr<WebSocketSession>& session);
    void unregisterSession(const std::shared_ptr<WebSocketSession>& session);
    const std::filesystem::path& documentRoot() const { return parameters_.documentRoot; }
    std::uint16_t listenPort() const { return parameters_.listenPort; }
    const UiServerHandlers& handlers() const { return handlers_; }

private:
    void startAccept();

    UiServerParameters parameters_;
    boost::asio::ip::tcp::acceptor acceptor_;
    std::set<std::shared_ptr<WebSocketSession>> sessions_;
    UiServerHandlers handlers_;
};

} // namespace citsbike
