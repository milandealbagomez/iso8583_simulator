#include "logger.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <system_error>
#include <thread>

class SocketHandle {
public:
    explicit SocketHandle(int fd = -1) : fd_(fd) {}

    ~SocketHandle() {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }

    SocketHandle(const SocketHandle&) = delete;
    SocketHandle& operator=(const SocketHandle&) = delete;

    int get() const {
        return fd_;
    }

    int release() {
        int result = fd_;
        fd_ = -1;
        return result;
    }

private:
    int fd_;
};

struct Endpoint {
    sockaddr_in address{};
    std::string original;
};

// Parse an endpoint in the form IPv4:port.
bool parse_endpoint(
    const std::string& input,
    Endpoint& endpoint,
    std::string& error
) {
    const std::size_t colon = input.find(':');

    if (colon == std::string::npos ||
        input.find(':', colon + 1) != std::string::npos) {
        error = "Expected IPv4:port";
        return false;
    }

    const std::string ip = input.substr(0, colon);
    const std::string port_text = input.substr(colon + 1);

    if (ip.empty() || port_text.empty()) {
        error = "IP address and port must not be empty";
        return false;
    }

    unsigned int port = 0;

    const char* begin = port_text.data();
    const char* end = begin + port_text.size();

    const auto result = std::from_chars(begin, end, port);

    if (result.ec != std::errc{} ||
        result.ptr != end ||
        port < 1 ||
        port > 65535) {
        error = "Port must be a number between 1 and 65535";
        return false;
    }

    sockaddr_in address{};

    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<uint16_t>(port));

    if (::inet_pton(AF_INET, ip.c_str(), &address.sin_addr) != 1) {
        error = "Invalid IPv4 address";
        return false;
    }

    endpoint.address = address;
    endpoint.original = input;

    return true;
}

// Create a dedicated TCP connection to the authorizer.
int connect_to_authorizer(const Endpoint& authorizer) {
    SocketHandle socket_handle(
        ::socket(AF_INET, SOCK_STREAM, 0)
    );

    if (socket_handle.get() < 0) {
        Logger::log(
            "ERROR",
            std::string("Cannot create authorizer socket: ") +
            std::strerror(errno)
        );
        return -1;
    }

    if (::connect(
            socket_handle.get(),
            reinterpret_cast<const sockaddr*>(&authorizer.address),
            sizeof(authorizer.address)
        ) < 0) {

        const int error = errno;

        Logger::log(
            "ERROR",
            "Cannot connect to authorizer " +
            authorizer.original + ": " + std::strerror(error)
        );

        return -1;
    }

    return socket_handle.release();
}

// Stop both forwarding directions after a fatal session error.
void abort_session(
    int client_fd,
    int authorizer_fd,
    std::atomic<bool>& failed
) {
    if (!failed.exchange(true)) {
        ::shutdown(client_fd, SHUT_RDWR);
        ::shutdown(authorizer_fd, SHUT_RDWR);
    }
}

// Forward all bytes received from source to destination.
// TCP read boundaries are not treated as message boundaries.
void relay_stream(
    int source_fd,
    int destination_fd,
    int client_fd,
    int authorizer_fd,
    const std::string& direction,
    std::atomic<bool>& failed
) {
    std::array<char, 8192> buffer{};

    while (!failed.load()) {

        const ssize_t received = ::recv(
            source_fd,
            buffer.data(),
            buffer.size(),
            0
        );

        // The remote side has closed its sending direction.
        if (received == 0) {
            Logger::log("INFO", direction + ": end of stream");

            // Propagate EOF without immediately closing the reverse direction.
            ::shutdown(destination_fd, SHUT_WR);

            return;
        }

        if (received < 0) {
            const int error = errno;

            if (error == EINTR) {
                continue;
            }

            if (!failed.load()) {
                Logger::log(
                    "ERROR",
                    direction + " receive failed: " +
                    std::strerror(error)
                );
            }

            abort_session(client_fd, authorizer_fd, failed);
            return;
        }

        // send() may write fewer bytes than requested.
        // Continue until every received byte has been forwarded.
        std::size_t total_sent = 0;

        while (total_sent < static_cast<std::size_t>(received)) {

            if (failed.load()) {
                return;
            }

            const ssize_t sent = ::send(
                destination_fd,
                buffer.data() + total_sent,
                static_cast<std::size_t>(received) - total_sent,
                MSG_NOSIGNAL
            );

            if (sent > 0) {
                total_sent += static_cast<std::size_t>(sent);
                continue;
            }

            if (sent < 0 && errno == EINTR) {
                continue;
            }

            const int error = (sent == 0) ? EPIPE : errno;

            if (!failed.load()) {
                Logger::log(
                    "ERROR",
                    direction + " send failed: " +
                    std::strerror(error)
                );
            }

            abort_session(client_fd, authorizer_fd, failed);
            return;
        }
    }
}

// One worker owns one client socket and its dedicated authorizer socket.
void handle_client(int client_fd, const Endpoint& authorizer) {

    SocketHandle client(client_fd);

    const int authorizer_raw =
        connect_to_authorizer(authorizer);

    if (authorizer_raw < 0) {
        Logger::log(
            "ERROR",
            "Closing client because authorizer connection failed"
        );
        return;
    }

    SocketHandle authorizer_socket(authorizer_raw);

    Logger::log(
        "INFO",
        "Client session connected to authorizer"
    );

    std::atomic<bool> failed{false};

    // First direction: client -> authorizer.
    std::thread client_to_authorizer(
        [&]() {
            relay_stream(
                client.get(),
                authorizer_socket.get(),
                client.get(),
                authorizer_socket.get(),
                "Client -> Authorizer",
                failed
            );
        }
    );

    // Second direction: authorizer -> client.
    // This worker thread handles the reverse direction.
    relay_stream(
        authorizer_socket.get(),
        client.get(),
        client.get(),
        authorizer_socket.get(),
        "Authorizer -> Client",
        failed
    );

    // Wait until the other forwarding direction has also finished.
    if (client_to_authorizer.joinable()) {
        client_to_authorizer.join();
    }

    Logger::log(
        "INFO",
        "Client session closed; sockets released"
    );
}

int main(int argc, char* argv[]) {

    if (argc != 3) {
        std::cerr
            << "Usage: " << argv[0]
            << " <listen IPv4:port> <authorizer IPv4:port>\n";

        return 2;
    }

    Endpoint listen_endpoint;
    Endpoint authorizer_endpoint;
    std::string error;

    if (!parse_endpoint(
            argv[1],
            listen_endpoint,
            error
        )) {

        std::cerr
            << "Invalid listening endpoint '"
            << argv[1] << "': " << error << '\n';

        return 2;
    }

    if (!parse_endpoint(
            argv[2],
            authorizer_endpoint,
            error
        )) {

        std::cerr
            << "Invalid authorizer endpoint '"
            << argv[2] << "': " << error << '\n';

        return 2;
    }

    // Create the listening socket.
    SocketHandle listener(
        ::socket(AF_INET, SOCK_STREAM, 0)
    );

    if (listener.get() < 0) {
        std::cerr
            << "Cannot create listening socket: "
            << std::strerror(errno) << '\n';

        return 1;
    }

    // Allow quick reuse of the listening address.
    int reuse = 1;

    if (::setsockopt(
            listener.get(),
            SOL_SOCKET,
            SO_REUSEADDR,
            &reuse,
            sizeof(reuse)
        ) < 0) {

        std::cerr
            << "Cannot configure listening socket: "
            << std::strerror(errno) << '\n';

        return 1;
    }

    // Bind to the requested IPv4 address and port.
    if (::bind(
            listener.get(),
            reinterpret_cast<const sockaddr*>(
                &listen_endpoint.address
            ),
            sizeof(listen_endpoint.address)
        ) < 0) {

        std::cerr
            << "Cannot bind to "
            << listen_endpoint.original << ": "
            << std::strerror(errno) << '\n';

        return 1;
    }

    // Start accepting connections.
    if (::listen(listener.get(), SOMAXCONN) < 0) {
        std::cerr
            << "Cannot start listening: "
            << std::strerror(errno) << '\n';

        return 1;
    }

    Logger::log(
        "INFO",
        "Gateway listening on " +
        listen_endpoint.original +
        " | Authorizer: " +
        authorizer_endpoint.original
    );

    // Main thread continuously accepts independent clients.
    while (true) {

        sockaddr_in client_address{};
        socklen_t client_length = sizeof(client_address);

        const int client_fd = ::accept(
            listener.get(),
            reinterpret_cast<sockaddr*>(&client_address),
            &client_length
        );

        if (client_fd < 0) {

            if (errno == EINTR) {
                continue;
            }

            Logger::log(
                "ERROR",
                std::string("Accept failed: ") +
                std::strerror(errno)
            );

            continue;
        }

        char client_ip[INET_ADDRSTRLEN] = {};

        ::inet_ntop(
            AF_INET,
            &client_address.sin_addr,
            client_ip,
            sizeof(client_ip)
        );

        const unsigned short client_port =
            ntohs(client_address.sin_port);

        Logger::log(
            "INFO",
            "Accepted client " +
            std::string(client_ip) + ":" +
            std::to_string(client_port)
        );

        // Give every accepted client its own worker thread.
        try {

            std::thread worker(
                [client_fd, authorizer_endpoint]() {
                    try {
                        handle_client(
                            client_fd,
                            authorizer_endpoint
                        );
                    } catch (const std::exception& exception) {
                        Logger::log(
                            "ERROR",
                            std::string("Client worker exception: ") +
                            exception.what()
                        );
                        // handle_client normally owns the socket.
                        // An exception before ownership is established
                        // is not expected in normal operation.
                    }
                }
            );

            worker.detach();

        } catch (const std::exception& exception) {

            ::close(client_fd);

            Logger::log(
                "ERROR",
                std::string("Cannot create client worker: ") +
                exception.what()
            );
        }
    }

    return 0;
}
