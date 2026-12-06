// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "ui_server.hpp"
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>
#include <deque>
#include <fstream>
#include <map>
#include <sstream>

namespace citsbike
{

namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
using tcp = boost::asio::ip::tcp;

namespace
{

struct StaticFile
{
    const char* fileName;
    const char* contentType;
};

// Whitelist: URL-Pfad -> Datei im Document-Root
const std::map<std::string, StaticFile, std::less<>> staticFiles {
    { "/", { "index.html", "text/html; charset=utf-8" } },
    { "/index.html", { "index.html", "text/html; charset=utf-8" } },
    { "/app.js", { "app.js", "text/javascript; charset=utf-8" } },
    { "/style.css", { "style.css", "text/css; charset=utf-8" } },
    { "/favicon.svg", { "favicon.svg", "image/svg+xml" } },
};

// Langsame Clients nicht unbegrenzt puffern lassen
constexpr std::size_t maximumQueuedMessages = 16;
// Client-Nachrichten sind klein (Position, Abo)
constexpr std::size_t maximumIncomingMessageSize = 4096;

const char* contentSecurityPolicy =
    "default-src 'self'; connect-src 'self'; img-src 'self' data:; "
    "style-src 'self'; script-src 'self'; frame-ancestors 'none'";

/**
 * Nennt der Host-Header diesen Rechner selbst? Nur dann kommt die Seite sicher von uns: Ein fremder Name, der auf
 * 127.0.0.1 umgebogen wird (DNS-Rebinding), erreicht zwar denselben Server, trägt aber seinen eigenen Namen im Header.
 */
bool isLoopbackHost(std::string_view host, std::uint16_t port)
{
    const std::string portSuffix = ":" + std::to_string(port);
    for (const std::string_view name : { "127.0.0.1", "localhost", "[::1]" }) {
        if (host == std::string(name) + portSuffix || (port == 80 && host == name)) {
            return true;
        }
    }
    return false;
}

} // namespace

class WebSocketSession : public ClientSession, public std::enable_shared_from_this<WebSocketSession>
{
public:
    WebSocketSession(tcp::socket&& socket, UiServer& server) :
        stream_(std::move(socket)), server_(server)
    {
        beast::error_code errorCode;
        const tcp::endpoint remote = beast::get_lowest_layer(stream_).socket().remote_endpoint(errorCode);
        loopback_ = !errorCode && remote.address().is_loopback();
    }

    template<class Body, class Allocator>
    void accept(http::request<Body, http::basic_fields<Allocator>> request)
    {
        stream_.set_option(websocket::stream_base::timeout::suggested(beast::role_type::server));
        stream_.read_message_max(maximumIncomingMessageSize);
        /*
         * WebSockets unterliegen nicht der Same-Origin-Policy: Ohne diese Prüfung könnte jede Webseite, die in
         * einem Browser auf diesem Rechner offen ist, als "lokal" durchgehen. Origin und Host liefert beide der
         * Aufrufer – deshalb muss der Host zusätzlich diesen Rechner nennen. Ohne Origin = kein Browser.
         */
        const std::string host { request[http::field::host] };
        const auto origin = request.find(http::field::origin);
        sameOrigin_ = origin == request.end()
            || (isLoopbackHost(host, server_.listenPort()) && origin->value() == "http://" + host);
        stream_.async_accept(request, [self = shared_from_this()](beast::error_code errorCode) {
            if (errorCode) {
                return;
            }
            self->server_.registerSession(self);
            if (self->server_.handlers().onConnect) {
                self->server_.handlers().onConnect(*self);
            }
            self->startRead();
        });
    }

    void send(std::string message) override
    {
        send(std::make_shared<const std::string>(std::move(message)));
    }

    void setLiveUpdates(bool enabled) override
    {
        liveUpdates_ = enabled;
    }

    bool liveUpdates() const
    {
        return liveUpdates_;
    }

    bool local() const override
    {
        return loopback_ && sameOrigin_;
    }

    void send(const std::shared_ptr<const std::string>& message)
    {
        if (queue_.size() >= maximumQueuedMessages) {
            // Älteste verwerfen – es zählt nur der aktuelle Zustand
            queue_.pop_front();
        }
        queue_.push_back(message);
        if (!writing_) {
            startWrite();
        }
    }

private:
    void startRead()
    {
        stream_.async_read(readBuffer_, [self = shared_from_this()](beast::error_code errorCode, std::size_t) {
            if (errorCode) {
                self->server_.unregisterSession(self);
                return;
            }
            if (self->stream_.got_text() && self->server_.handlers().onMessage) {
                const std::string text = beast::buffers_to_string(self->readBuffer_.data());
                self->server_.handlers().onMessage(*self, text);
            }
            self->readBuffer_.consume(self->readBuffer_.size());
            self->startRead();
        });
    }

    void startWrite()
    {
        if (queue_.empty()) {
            writing_ = false;
            return;
        }
        writing_ = true;
        currentMessage_ = queue_.front();
        queue_.pop_front();
        stream_.text(true);
        stream_.async_write(boost::asio::buffer(*currentMessage_), [self = shared_from_this()](beast::error_code errorCode, std::size_t) {
            if (errorCode) {
                self->writing_ = false;
                self->server_.unregisterSession(self);
                return;
            }
            self->startWrite();
        });
    }

    websocket::stream<beast::tcp_stream> stream_;
    UiServer& server_;
    beast::flat_buffer readBuffer_;
    std::deque<std::shared_ptr<const std::string>> queue_;
    std::shared_ptr<const std::string> currentMessage_;
    bool writing_ = false;
    // Bestehende Anzeige erwartet den Lagebild-Strom ohne Abo – daher standardmäßig an
    bool liveUpdates_ = true;
    bool loopback_ = false;
    bool sameOrigin_ = false;
};

class HttpSession : public std::enable_shared_from_this<HttpSession>
{
public:
    HttpSession(tcp::socket&& socket, UiServer& server) :
        stream_(std::move(socket)), server_(server)
    {
    }

    void start()
    {
        startRead();
    }

private:
    void startRead()
    {
        request_ = {};
        stream_.expires_after(std::chrono::seconds(30));
        http::async_read(stream_, buffer_, request_, [self = shared_from_this()](beast::error_code errorCode, std::size_t) {
            self->onRead(errorCode);
        });
    }

    void onRead(beast::error_code errorCode)
    {
        if (errorCode) {
            stream_.socket().shutdown(tcp::socket::shutdown_send, errorCode);
            return;
        }

        if (websocket::is_upgrade(request_)) {
            if (request_.target() == "/ws") {
                stream_.expires_never();
                std::make_shared<WebSocketSession>(stream_.release_socket(), server_)->accept(std::move(request_));
            } else {
                respond(errorResponse(http::status::not_found, "Unbekannter WebSocket-Endpunkt"));
            }
            return;
        }

        respond(handleRequest());
    }

    http::response<http::string_body> errorResponse(http::status status, const std::string& text) const
    {
        http::response<http::string_body> response { status, request_.version() };
        response.set(http::field::content_type, "text/plain; charset=utf-8");
        response.keep_alive(request_.keep_alive());
        response.body() = text;
        response.prepare_payload();
        return response;
    }

    http::response<http::string_body> handleRequest() const
    {
        if (request_.method() != http::verb::get && request_.method() != http::verb::head) {
            return errorResponse(http::status::method_not_allowed, "Nur GET/HEAD");
        }

        // Query-String abschneiden, danach exakt gegen die Whitelist prüfen
        std::string_view target = request_.target();
        target = target.substr(0, target.find('?'));
        const auto entry = staticFiles.find(target);
        if (entry == staticFiles.end()) {
            return errorResponse(http::status::not_found, "Nicht gefunden");
        }

        std::ifstream file(server_.documentRoot() / entry->second.fileName, std::ios::binary);
        if (!file) {
            return errorResponse(http::status::internal_server_error, "Datei fehlt im Document-Root");
        }
        std::ostringstream content;
        content << file.rdbuf();

        http::response<http::string_body> response { http::status::ok, request_.version() };
        response.set(http::field::content_type, entry->second.contentType);
        response.set(http::field::cache_control, "no-cache");
        response.set("Content-Security-Policy", contentSecurityPolicy);
        response.set("X-Content-Type-Options", "nosniff");
        response.keep_alive(request_.keep_alive());
        if (request_.method() == http::verb::get) {
            response.body() = content.str();
        }
        response.prepare_payload();
        return response;
    }

    void respond(http::response<http::string_body>&& response)
    {
        auto sharedResponse = std::make_shared<http::response<http::string_body>>(std::move(response));
        http::async_write(stream_, *sharedResponse, [self = shared_from_this(), sharedResponse](beast::error_code errorCode, std::size_t) {
            if (errorCode || !sharedResponse->keep_alive()) {
                self->stream_.socket().shutdown(tcp::socket::shutdown_send, errorCode);
                return;
            }
            self->startRead();
        });
    }

    beast::tcp_stream stream_;
    UiServer& server_;
    beast::flat_buffer buffer_;
    http::request<http::string_body> request_;
};

UiServer::UiServer(boost::asio::io_context& ioContext, const UiServerParameters& parameters) :
    parameters_(parameters),
    acceptor_(ioContext)
{
    const tcp::endpoint endpoint { boost::asio::ip::make_address(parameters_.listenAddress), parameters_.listenPort };
    acceptor_.open(endpoint.protocol());
    acceptor_.set_option(boost::asio::socket_base::reuse_address(true));
    acceptor_.bind(endpoint);
    acceptor_.listen();
    startAccept();
}

void UiServer::startAccept()
{
    acceptor_.async_accept([this](beast::error_code errorCode, tcp::socket socket) {
        if (errorCode == boost::asio::error::operation_aborted) {
            return;
        }
        if (!errorCode) {
            std::make_shared<HttpSession>(std::move(socket), *this)->start();
        }
        startAccept();
    });
}

void UiServer::broadcast(const std::string& message, Audience audience)
{
    auto sharedMessage = std::make_shared<const std::string>(message);
    for (const auto& session : sessions_) {
        if (audience == Audience::liveSubscribers && !session->liveUpdates()) {
            continue;
        }
        if (audience == Audience::localClients && !session->local()) {
            continue;
        }
        session->send(sharedMessage);
    }
}

void UiServer::registerSession(const std::shared_ptr<WebSocketSession>& session)
{
    sessions_.insert(session);
}

void UiServer::unregisterSession(const std::shared_ptr<WebSocketSession>& session)
{
    sessions_.erase(session);
}

} // namespace citsbike
