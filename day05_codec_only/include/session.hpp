#pragma once

#include "database.hpp"
#include "iso8583_parser.hpp"

#include <boost/asio.hpp>
#include <array>
#include <chrono>
#include <cstddef>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>

namespace payment_gateway {

namespace asio = boost::asio;
using tcp = asio::ip::tcp;

class Session : public std::enable_shared_from_this<Session> {
public:
    Session(asio::io_context& io, tcp::endpoint destination);
    tcp::socket& client();
    void start();

private:
    using Clock = std::chrono::steady_clock;

    void read_client();
    void read_authorizer();
    void consume_client_bytes(const char* data, std::size_t size);
    void consume_authorizer_bytes(const char* data, std::size_t size);

    void record_transaction(const ParsedMessage& msg, const char* direction);
    bool record_local_decline(const ParsedMessage& msg, const std::string& outcome);

    void enqueue_upstream(std::string frame);
    void enqueue_client(std::string frame);
    void ensure_authorizer_connection();
    void write_upstream();
    void write_client();
    void arm_upstream_timeout();
    void update_half_closes();

    static void half_close(tcp::socket& socket);
    void finish_if_done();
    void protocol_failure(const char* reason);
    void stop();

    std::unique_ptr<Database> database_;
    tcp::socket client_;
    tcp::socket authorizer_;
    tcp::endpoint destination_;

    asio::steady_timer connect_timer_;
    asio::steady_timer upstream_timer_;
    std::chrono::milliseconds connect_timeout_{2000};
    std::chrono::milliseconds upstream_timeout_{5000};

    std::array<char, 16384> to_authorizer_{};
    std::array<char, 16384> to_client_{};

    std::string pending_requests_;
    std::string pending_responses_;
    std::deque<std::string> upstream_writes_;
    std::deque<std::string> client_writes_;
    std::unordered_map<std::string, Clock::time_point> request_started_;

    std::size_t outstanding_upstream_ = 0;
    bool authorizer_connecting_ = false;
    bool authorizer_connected_ = false;
    bool upstream_write_active_ = false;
    bool client_write_active_ = false;
    bool upstream_timer_active_ = false;
    bool client_eof_ = false;
    bool authorizer_eof_ = false;
    bool stopped_ = false;
};

void serve_client(tcp::socket::native_handle_type fd, tcp::endpoint destination);

} // namespace payment_gateway
