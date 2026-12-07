#include "session.hpp"
#include "logger.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unistd.h>

namespace payment_gateway {
namespace {

struct PolicyDecision {
    std::string decline_code;
    const char* reason = "eligible";
};

std::string now_utc() {
    const std::time_t value = std::time(nullptr);
    std::tm utc{};
    if (gmtime_r(&value, &utc) == nullptr) {
        throw DatabaseError("UTC timestamp conversion failed");
    }
    char buffer[32]{};
    if (std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc) == 0) {
        throw DatabaseError("UTC timestamp formatting failed");
    }
    return buffer;
}

std::string transaction_date(const std::string& mmdd) {
    if (mmdd.size() != 4 ||
        mmdd.find_first_not_of("0123456789") != std::string::npos) {
        throw DatabaseError("invalid transaction date");
    }

    const int month = std::stoi(mmdd.substr(0, 2));
    const int day = std::stoi(mmdd.substr(2, 2));
    if (month < 1 || month > 12 || day < 1 || day > 31) {
        throw DatabaseError("invalid transaction date");
    }

    const std::time_t current = std::time(nullptr);
    std::tm current_utc{};
    if (gmtime_r(&current, &current_utc) == nullptr) {
        throw DatabaseError("UTC date conversion failed");
    }

    std::tm candidate = current_utc;
    candidate.tm_mon = month - 1;
    candidate.tm_mday = day;
    candidate.tm_hour = 12;
    candidate.tm_min = 0;
    candidate.tm_sec = 0;
    candidate.tm_isdst = 0;

    std::time_t timestamp = timegm(&candidate);
    if (timestamp > current + 15552000) {
        candidate.tm_year -= 1;
    } else if (timestamp < current - 15552000) {
        candidate.tm_year += 1;
    }
    timestamp = timegm(&candidate);

    std::tm checked{};
    if (gmtime_r(&timestamp, &checked) == nullptr ||
        checked.tm_mon != month - 1 || checked.tm_mday != day) {
        throw DatabaseError("invalid calendar transaction date");
    }

    char result[11]{};
    if (std::strftime(result, sizeof(result), "%Y-%m-%d", &checked) == 0) {
        throw DatabaseError("transaction date formatting failed");
    }
    return result;
}

std::string right_trim(std::string value) {
    while (!value.empty() && value.back() == ' ') {
        value.pop_back();
    }
    return value;
}

bool all_digits(const std::string& value) {
    return !value.empty() &&
        std::all_of(value.begin(), value.end(), [](unsigned char c) {
            return std::isdigit(c) != 0;
        });
}

bool luhn_valid(const std::string& pan) {
    if (pan.size() < 12 || pan.size() > 19 || !all_digits(pan)) {
        return false;
    }

    unsigned sum = 0;
    bool double_digit = false;
    for (auto it = pan.rbegin(); it != pan.rend(); ++it) {
        unsigned digit = static_cast<unsigned>(*it - '0');
        if (double_digit) {
            digit *= 2U;
            if (digit > 9U) digit -= 9U;
        }
        sum += digit;
        double_digit = !double_digit;
    }
    return (sum % 10U) == 0U;
}

bool has_correlation_fields(const ParsedMessage& message) {
    return message.present[11] && message.present[13] && message.present[37];
}

std::string correlation_key(const ParsedMessage& message) {
    return message.fields[11] + "|" + message.fields[37] + "|" +
           transaction_date(message.fields[13]);
}

std::string operation_for(const std::string& mti, bool request) {
    if (request) {
        if (mti == "0100") return "AUTHORIZATION";
        if (mti == "0200") return "FINANCIAL";
        if (mti == "0220") return "ADVICE";
        if (mti == "0420") return "REVERSAL";
    } else {
        if (mti == "0110") return "AUTHORIZATION";
        if (mti == "0210") return "FINANCIAL";
        if (mti == "0230") return "ADVICE";
        if (mti == "0430") return "REVERSAL";
    }
    return {};
}

bool is_policy_request(const std::string& mti) {
    return mti == "0100" || mti == "0200";
}

PolicyDecision evaluate_policy(const ParsedMessage& message, Database& database) {
    // Rule 1: amount must be numeric, present, and strictly below 1,000,000.
    if (!message.present[4]) {
        return {"30", "missing amount"};
    }
    if (!all_digits(message.fields[4])) {
        return {"30", "invalid amount format"};
    }
    const std::int64_t amount = std::stoll(message.fields[4]);
    if (amount >= 1000000) {
        return {"61", "amount limit"};
    }

    // Rule 2: DE2 must contain a valid-length PAN with a passing Luhn check.
    if (!message.present[2]) {
        return {"30", "missing PAN"};
    }
    if (!luhn_valid(message.fields[2])) {
        return {"14", "invalid PAN"};
    }

    // Rule 3: DE42 is a fixed-width merchant identifier and must be listed.
    if (!message.present[42]) {
        return {"30", "missing merchant"};
    }
    if (message.fields[42].size() != 15) {
        return {"30", "invalid merchant field format"};
    }

    auto lookup = database.prepare(
        "SELECT 1 FROM authorized_merchants WHERE merchant_ref=:merchant LIMIT 1");
    lookup.bind(":merchant", std::string_view(message.fields[42]));
    if (!lookup.step()) {
        return {"03", "unregistered merchant"};
    }

    return {};
}

std::string frame_payload(const std::string& payload) {
    if (payload.empty() || payload.size() > 65535U) {
        throw ComposeError("invalid framed payload size");
    }
    const auto length = static_cast<unsigned>(payload.size());
    std::string frame;
    frame.reserve(payload.size() + 2U);
    frame.push_back(static_cast<char>((length >> 8U) & 0xffU));
    frame.push_back(static_cast<char>(length & 0xffU));
    frame.append(payload);
    return frame;
}

std::string compose_local_response(const ParsedMessage& request,
                                   const std::string& response_code) {
    ParsedMessage response{};
    response.mti = request.mti == "0100" ? "0110" : "0210";

    if (request.present[11]) {
        response.present[11] = true;
        response.fields[11] = request.fields[11];
    }
    if (request.present[37]) {
        response.present[37] = true;
        response.fields[37] = request.fields[37];
    }
    response.present[39] = true;
    response.fields[39] = response_code;

    Iso8583Parser codec;
    return frame_payload(codec.compose(response));
}

long configured_timeout_ms(const char* name, long default_value,
                           long minimum, long maximum) {
    const char* text = std::getenv(name);
    if (text == nullptr || *text == '\0') return default_value;

    char* end = nullptr;
    errno = 0;
    const long value = std::strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' ||
        value < minimum || value > maximum) {
        throw std::runtime_error(std::string("invalid timeout setting: ") + name);
    }
    return value;
}

long long elapsed_ms(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
}

} // namespace

void Session::record_transaction(const ParsedMessage& msg, const char* direction) {
    if (!database_) return;

    const bool is_request = std::string(direction) == "request";
    const std::string operation = operation_for(msg.mti, is_request);
    if (operation.empty() || !has_correlation_fields(msg)) return;

    const std::string& stan = msg.fields[11];
    const std::string& rrn = msg.fields[37];
    const std::string day = transaction_date(msg.fields[13]);
    auto tx = database_->begin_transaction();

    if (is_request) {
        auto existing = database_->prepare(
            "SELECT id FROM transactions WHERE stan=:stan AND rrn=:rrn "
            "AND transaction_date=:day AND operation=:operation LIMIT 1");
        existing.bind(":stan", std::string_view(stan));
        existing.bind(":rrn", std::string_view(rrn));
        existing.bind(":day", std::string_view(day));
        existing.bind(":operation", std::string_view(operation));
        if (existing.step()) {
            tx.commit();
            return;
        }

        const bool valid_amount = msg.present[4] && all_digits(msg.fields[4]);
        const std::int64_t amount = valid_amount
            ? static_cast<std::int64_t>(std::stoll(msg.fields[4])) : 0;
        auto insert = database_->prepare(
            "INSERT INTO transactions(stan,rrn,transaction_date,cardholder_ref,merchant_ref,"
            "operation,amount_minor,currency,status,outcome_code,created_at,completed_at) "
            "VALUES(:stan,:rrn,:day,NULL,:merchant,:op,:amount,:currency,'PENDING',NULL,:created,NULL)");
        insert.bind(":stan", std::string_view(stan));
        insert.bind(":rrn", std::string_view(rrn));
        insert.bind(":day", std::string_view(day));
        if (msg.present[42]) {
            const std::string merchant = right_trim(msg.fields[42]);
            insert.bind(":merchant", std::string_view(merchant));
        } else {
            insert.bind_null(":merchant");
        }
        insert.bind(":op", std::string_view(operation));
        if (valid_amount) insert.bind(":amount", amount);
        else insert.bind_null(":amount");
        if (msg.present[49]) insert.bind(":currency", std::string_view(msg.fields[49]));
        else insert.bind_null(":currency");
        const std::string created = now_utc();
        insert.bind(":created", std::string_view(created));
        (void)insert.step();
    } else {
        if (!msg.present[39]) {
            tx.commit();
            return;
        }
        auto update = database_->prepare(
            "UPDATE transactions SET status=:status, outcome_code=:code, completed_at=:completed "
            "WHERE id=(SELECT id FROM transactions WHERE stan=:stan AND rrn=:rrn "
            "AND transaction_date=:day AND operation=:operation ORDER BY id DESC LIMIT 1) "
            "AND status='PENDING'");
        const std::string status = msg.fields[39] == "00" ? "APPROVED" : "DECLINED";
        update.bind(":status", std::string_view(status));
        update.bind(":code", std::string_view(msg.fields[39]));
        const std::string completed = now_utc();
        update.bind(":completed", std::string_view(completed));
        update.bind(":stan", std::string_view(stan));
        update.bind(":rrn", std::string_view(rrn));
        update.bind(":day", std::string_view(day));
        update.bind(":operation", std::string_view(operation));
        (void)update.step();
    }
    tx.commit();
}

bool Session::record_local_decline(const ParsedMessage& msg,
                                   const std::string& outcome) {
    if (!database_) {
        throw DatabaseError("database unavailable");
    }
    if (!has_correlation_fields(msg)) {
        return false;
    }

    const std::string operation = operation_for(msg.mti, true);
    if (operation.empty()) return false;

    const std::string& stan = msg.fields[11];
    const std::string& rrn = msg.fields[37];
    const std::string day = transaction_date(msg.fields[13]);
    const std::string completed = now_utc();

    auto tx = database_->begin_transaction();
    std::int64_t existing_id = 0;
    {
        auto existing = database_->prepare(
            "SELECT id FROM transactions WHERE stan=:stan AND rrn=:rrn "
            "AND transaction_date=:day AND operation=:operation "
            "ORDER BY id DESC LIMIT 1");
        existing.bind(":stan", std::string_view(stan));
        existing.bind(":rrn", std::string_view(rrn));
        existing.bind(":day", std::string_view(day));
        existing.bind(":operation", std::string_view(operation));
        if (existing.step()) existing_id = existing.column_int64(0);
    }

    if (existing_id != 0) {
        auto update = database_->prepare(
            "UPDATE transactions SET status='DECLINED', outcome_code=:outcome, "
            "completed_at=:completed WHERE id=:id");
        update.bind(":outcome", std::string_view(outcome));
        update.bind(":completed", std::string_view(completed));
        update.bind(":id", existing_id);
        (void)update.step();
    } else {
        auto insert = database_->prepare(
            "INSERT INTO transactions(stan,rrn,transaction_date,cardholder_ref,merchant_ref,"
            "operation,amount_minor,currency,status,outcome_code,created_at,completed_at) "
            "VALUES(:stan,:rrn,:day,NULL,:merchant,:op,:amount,:currency,'DECLINED',:outcome,:created,:completed)");
        insert.bind(":stan", std::string_view(stan));
        insert.bind(":rrn", std::string_view(rrn));
        insert.bind(":day", std::string_view(day));
        if (msg.present[42]) {
            const std::string merchant = right_trim(msg.fields[42]);
            insert.bind(":merchant", std::string_view(merchant));
        } else {
            insert.bind_null(":merchant");
        }
        insert.bind(":op", std::string_view(operation));
        if (msg.present[4] && all_digits(msg.fields[4])) {
            const std::int64_t amount = std::stoll(msg.fields[4]);
            insert.bind(":amount", amount);
        } else {
            insert.bind_null(":amount");
        }
        if (msg.present[49]) insert.bind(":currency", std::string_view(msg.fields[49]));
        else insert.bind_null(":currency");
        insert.bind(":outcome", std::string_view(outcome));
        insert.bind(":created", std::string_view(completed));
        insert.bind(":completed", std::string_view(completed));
        (void)insert.step();
    }

    tx.commit();
    return true;
}

Session::Session(asio::io_context& io, tcp::endpoint destination)
    : client_(io),
      authorizer_(io),
      destination_(destination),
      connect_timer_(io),
      upstream_timer_(io) {
    connect_timeout_ = std::chrono::milliseconds(
        configured_timeout_ms("ISO8583_CONNECT_TIMEOUT_MS", 2000, 50, 30000));
    upstream_timeout_ = std::chrono::milliseconds(
        configured_timeout_ms("ISO8583_UPSTREAM_TIMEOUT_MS", 5000, 50, 120000));

    const char* path = std::getenv("ISO8583_DB_PATH");
    if (path != nullptr && *path != '\0') {
        try {
            database_ = std::make_unique<Database>(path);
        } catch (const std::exception&) {
            log("Database unavailable during session setup");
        }
    }
}

tcp::socket& Session::client() {
    return client_;
}

void Session::start() {
    // Read client traffic immediately. Locally rejected transactions do not
    // need an upstream connection at all.
    read_client();
}

void Session::read_client() {
    auto self = shared_from_this();
    client_.async_read_some(asio::buffer(to_authorizer_),
        [self](const boost::system::error_code& error, std::size_t bytes) {
            if (self->stopped_) return;
            if (error == asio::error::eof) {
                if (!self->pending_requests_.empty()) {
                    self->protocol_failure("truncated client frame");
                    return;
                }
                self->client_eof_ = true;
                self->update_half_closes();
                self->finish_if_done();
            } else if (error) {
                self->stop();
            } else {
                self->consume_client_bytes(self->to_authorizer_.data(), bytes);
                if (!self->stopped_) self->read_client();
            }
        });
}

void Session::consume_client_bytes(const char* data, std::size_t size) {
    pending_requests_.append(data, size);

    while (!stopped_ && pending_requests_.size() >= 2U) {
        const auto* bytes = reinterpret_cast<const unsigned char*>(pending_requests_.data());
        const std::size_t length =
            (static_cast<std::size_t>(bytes[0]) << 8U) |
             static_cast<std::size_t>(bytes[1]);

        if (length < 4U) {
            protocol_failure("invalid client frame length");
            return;
        }
        if (pending_requests_.size() < length + 2U) return;

        std::string frame = pending_requests_.substr(0, length + 2U);
        std::string payload = pending_requests_.substr(2U, length);
        pending_requests_.erase(0, length + 2U);

        ParsedMessage message;
        try {
            static const Iso8583Parser codec{};
            message = codec.parse(payload);
        } catch (const ParseError&) {
            // The supplied Day 4 project treats network-management traffic
            // as transparent control traffic, including its minimal heartbeat.
            // It is never policy-checked or persisted.
            const std::string mti = payload.substr(0, 4);
            if (mti == "0800" || mti == "0810") {
                log("unparsed ISO8583 frame in network-management traffic; forwarding unchanged");
                enqueue_upstream(std::move(frame));
                continue;
            }
            protocol_failure("unparseable client ISO8583 frame");
            return;
        }

        const auto received_at = Clock::now();
        if (is_policy_request(message.mti)) {
            if (!database_) {
                log("Policy evaluation unavailable: database is not ready");
                stop();
                return;
            }

            PolicyDecision decision;
            try {
                decision = evaluate_policy(message, *database_);
            } catch (const std::exception&) {
                log("Policy evaluation failed due to a database or technical error");
                stop();
                return;
            }

            if (decision.decline_code.empty() && !has_correlation_fields(message)) {
                decision = {"30", "missing transaction correlation fields"};
            }

            if (!decision.decline_code.empty()) {
                try {
                    const bool persisted = record_local_decline(message, decision.decline_code);
                    if (!persisted) {
                        log("Local format decline could not be correlated for persistence");
                    }
                    const std::string response = compose_local_response(
                        message, decision.decline_code);
                    enqueue_client(response);
                    log("policy outcome=DECLINED DE39=" + decision.decline_code +
                        " local_latency_ms=" + std::to_string(elapsed_ms(received_at)));
                } catch (const std::exception&) {
                    log("Local decline could not be safely composed or persisted");
                    stop();
                    return;
                }
                continue;
            }

            try {
                record_transaction(message, "request");
            } catch (const std::exception&) {
                log("Eligible request persistence failed; request not forwarded");
                stop();
                return;
            }

            log("policy outcome=FORWARDED queue_latency_ms=" +
                std::to_string(elapsed_ms(received_at)));
        } else {
            try {
                record_transaction(message, "request");
            } catch (const std::exception&) {
                // Preserve transparent forwarding for non-policy messages;
                // persistence failure is diagnostic, not a fabricated decline.
                log("Non-policy transaction persistence failed");
            }
        }

        if (has_correlation_fields(message)) {
            try {
                request_started_[correlation_key(message)] = received_at;
            } catch (const std::exception&) {
                log("Forwarded request timing correlation unavailable");
            }
        }
        enqueue_upstream(std::move(frame));
    }
}

void Session::ensure_authorizer_connection() {
    if (stopped_ || authorizer_connected_ || authorizer_connecting_) return;
    authorizer_connecting_ = true;

    boost::system::error_code open_error;
    authorizer_.open(destination_.protocol(), open_error);
    if (open_error) {
        log("Authorizer socket could not be opened");
        stop();
        return;
    }

    auto self = shared_from_this();
    connect_timer_.expires_after(connect_timeout_);
    connect_timer_.async_wait([self](const boost::system::error_code& error) {
        if (!error && !self->stopped_ && self->authorizer_connecting_) {
            log("Authorizer connection timed out");
            boost::system::error_code ignored;
            self->authorizer_.cancel(ignored);
            self->stop();
        }
    });

    authorizer_.async_connect(destination_,
        [self](const boost::system::error_code& error) {
            self->connect_timer_.cancel();
            self->authorizer_connecting_ = false;
            if (self->stopped_) return;
            if (error) {
                log("Authorizer connection failed");
                self->stop();
                return;
            }
            self->authorizer_connected_ = true;
            self->read_authorizer();
            self->write_upstream();
            self->update_half_closes();
        });
}

void Session::enqueue_upstream(std::string frame) {
    if (stopped_) return;
    upstream_writes_.push_back(std::move(frame));
    if (outstanding_upstream_ == 0U) arm_upstream_timeout();
    ++outstanding_upstream_;
    ensure_authorizer_connection();
    write_upstream();
}

void Session::enqueue_client(std::string frame) {
    if (stopped_) return;
    client_writes_.push_back(std::move(frame));
    write_client();
}

void Session::write_upstream() {
    if (stopped_ || !authorizer_connected_ || upstream_write_active_ ||
        upstream_writes_.empty()) {
        update_half_closes();
        return;
    }

    upstream_write_active_ = true;
    auto self = shared_from_this();
    asio::async_write(authorizer_, asio::buffer(upstream_writes_.front()),
        [self](const boost::system::error_code& error, std::size_t) {
            self->upstream_write_active_ = false;
            if (self->stopped_) return;
            if (error) {
                log("Upstream request write failed");
                self->stop();
                return;
            }
            self->upstream_writes_.pop_front();
            self->write_upstream();
            self->update_half_closes();
        });
}

void Session::write_client() {
    if (stopped_ || client_write_active_ || client_writes_.empty()) {
        update_half_closes();
        return;
    }

    client_write_active_ = true;
    auto self = shared_from_this();
    asio::async_write(client_, asio::buffer(client_writes_.front()),
        [self](const boost::system::error_code& error, std::size_t) {
            self->client_write_active_ = false;
            if (self->stopped_) return;
            if (error) {
                self->stop();
                return;
            }
            self->client_writes_.pop_front();
            self->write_client();
            self->update_half_closes();
        });
}

void Session::read_authorizer() {
    if (stopped_ || !authorizer_connected_) return;
    auto self = shared_from_this();
    authorizer_.async_read_some(asio::buffer(to_client_),
        [self](const boost::system::error_code& error, std::size_t bytes) {
            if (self->stopped_) return;
            if (error == asio::error::eof) {
                if (!self->pending_responses_.empty()) {
                    self->protocol_failure("truncated upstream response frame");
                    return;
                }
                self->authorizer_eof_ = true;
                if (self->outstanding_upstream_ != 0U) {
                    log("Upstream closed before all responses arrived");
                }
                self->half_close(self->client_);
                self->finish_if_done();
            } else if (error) {
                self->stop();
            } else {
                self->consume_authorizer_bytes(self->to_client_.data(), bytes);
                if (!self->stopped_) self->read_authorizer();
            }
        });
}

void Session::consume_authorizer_bytes(const char* data, std::size_t size) {
    pending_responses_.append(data, size);

    while (!stopped_ && pending_responses_.size() >= 2U) {
        const auto* bytes = reinterpret_cast<const unsigned char*>(pending_responses_.data());
        const std::size_t length =
            (static_cast<std::size_t>(bytes[0]) << 8U) |
             static_cast<std::size_t>(bytes[1]);
        if (length < 4U) {
            protocol_failure("invalid upstream frame length");
            return;
        }
        if (pending_responses_.size() < length + 2U) return;

        std::string frame = pending_responses_.substr(0, length + 2U);
        std::string payload = pending_responses_.substr(2U, length);
        pending_responses_.erase(0, length + 2U);

        ParsedMessage message;
        try {
            static const Iso8583Parser codec{};
            message = codec.parse(payload);
        } catch (const ParseError&) {
            const std::string mti = payload.substr(0, 4);
            if (mti == "0800" || mti == "0810") {
                log("unparsed ISO8583 frame in network-management response; forwarding unchanged");
                enqueue_client(std::move(frame));
                if (outstanding_upstream_ > 0U) --outstanding_upstream_;
                upstream_timer_.cancel();
                upstream_timer_active_ = false;
                if (outstanding_upstream_ > 0U) arm_upstream_timeout();
                continue;
            }
            protocol_failure("unparseable upstream ISO8583 frame");
            return;
        }

        try {
            record_transaction(message, "response");
        } catch (const std::exception&) {
            // The actual upstream response remains authoritative. Do not
            // invent an outcome merely because recording the response failed.
            log("Upstream response persistence failed");
        }

        if (has_correlation_fields(message)) {
            try {
                const std::string key = correlation_key(message);
                const auto found = request_started_.find(key);
                if (found != request_started_.end()) {
                    const std::string outcome = message.present[39]
                        ? message.fields[39] : "not_provided";
                    log("upstream outcome=" + outcome + " round_trip_ms=" +
                        std::to_string(elapsed_ms(found->second)));
                    request_started_.erase(found);
                }
            } catch (const std::exception&) {
                log("Upstream response timing correlation unavailable");
            }
        }

        if (outstanding_upstream_ > 0U) --outstanding_upstream_;
        upstream_timer_.cancel();
        upstream_timer_active_ = false;
        if (outstanding_upstream_ > 0U) arm_upstream_timeout();

        enqueue_client(std::move(frame));
    }
}

void Session::arm_upstream_timeout() {
    if (stopped_ || outstanding_upstream_ == 0U || upstream_timer_active_) return;
    upstream_timer_active_ = true;
    auto self = shared_from_this();
    upstream_timer_.expires_after(upstream_timeout_);
    upstream_timer_.async_wait([self](const boost::system::error_code& error) {
        if (!error && !self->stopped_ && self->outstanding_upstream_ > 0U) {
            log("Upstream response timed out; outcome remains unknown");
            self->stop();
        }
    });
}

void Session::half_close(tcp::socket& socket) {
    boost::system::error_code ignored;
    socket.shutdown(tcp::socket::shutdown_send, ignored);
}

void Session::update_half_closes() {
    if (client_eof_ && authorizer_connected_ && upstream_writes_.empty() &&
        !upstream_write_active_) {
        half_close(authorizer_);
    }
    if (authorizer_eof_ && client_writes_.empty() && !client_write_active_) {
        half_close(client_);
    }
}

void Session::finish_if_done() {
    if (client_eof_ && authorizer_eof_ && client_writes_.empty() &&
        upstream_writes_.empty() && !client_write_active_ && !upstream_write_active_) {
        stop();
    }
    if (client_eof_ && !authorizer_connected_ && !authorizer_connecting_ &&
        upstream_writes_.empty() && client_writes_.empty() && !client_write_active_) {
        stop();
    }
}

void Session::protocol_failure(const char* reason) {
    log(std::string("Protocol error: ") + reason + "; closing session without forwarding frame");
    stop();
}

void Session::stop() {
    if (stopped_) return;
    stopped_ = true;
    boost::system::error_code ignored;
    connect_timer_.cancel(ignored);
    upstream_timer_.cancel(ignored);
    client_.close(ignored);
    authorizer_.close(ignored);
}

void serve_client(tcp::socket::native_handle_type fd, tcp::endpoint destination) {
    try {
        asio::io_context io;
        auto session = std::make_shared<Session>(io, destination);
        boost::system::error_code error;
        session->client().assign(tcp::v4(), fd, error);
        if (error) {
            ::close(fd);
            throw std::runtime_error("Socket assignment failed");
        }
        session->start();
        io.run();
    } catch (const std::exception&) {
        log("Client session failed safely");
    }
}

} // namespace payment_gateway
