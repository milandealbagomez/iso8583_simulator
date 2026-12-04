#include "session.hpp"
#include "logger.hpp"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unistd.h>

namespace payment_gateway {
namespace {

bool has_field(const ParsedMessage& message, std::size_t de) {
    return de < message.present.size() && message.present[de];
}

std::string field(const ParsedMessage& message, std::size_t de) {
    if (!has_field(message, de)) {
        throw std::runtime_error("required ISO8583 field is absent");
    }
    return message.fields[de];
}

bool is_digits(const std::string& value) {
    return !value.empty() &&
        std::all_of(value.begin(), value.end(),
                    [](unsigned char c) { return std::isdigit(c) != 0; });
}

std::string utc_timestamp() {
    const std::time_t now = std::time(nullptr);
    std::tm value{};
    if (gmtime_r(&now, &value) == nullptr) {
        throw std::runtime_error("UTC timestamp conversion failed");
    }

    std::ostringstream out;
    out << std::put_time(&value, "%Y-%m-%dT%H:%M:%SZ");
    return out.str();
}

// DE13 contains MMDD. Choose the valid date nearest to the current UTC date,
// which handles transactions around New Year's Eve.
std::string transaction_day(const std::string& mmdd) {
    if (mmdd.size() != 4 || !is_digits(mmdd)) {
        throw std::runtime_error("invalid transaction date");
    }

    const int month = std::stoi(mmdd.substr(0, 2));
    const int day = std::stoi(mmdd.substr(2, 2));

    const std::time_t now = std::time(nullptr);
    std::tm current{};
    if (gmtime_r(&now, &current) == nullptr) {
        throw std::runtime_error("UTC date conversion failed");
    }

    const int current_year = current.tm_year + 1900;
    std::time_t best_time = 0;
    long long best_distance = -1;

    for (int year = current_year - 1; year <= current_year + 1; ++year) {
        std::tm candidate{};
        candidate.tm_year = year - 1900;
        candidate.tm_mon = month - 1;
        candidate.tm_mday = day;
        candidate.tm_hour = 12;
        candidate.tm_isdst = 0;

        const std::time_t candidate_time = timegm(&candidate);
        std::tm check{};
        if (gmtime_r(&candidate_time, &check) == nullptr ||
            check.tm_year != year - 1900 ||
            check.tm_mon != month - 1 ||
            check.tm_mday != day) {
            continue;
        }

        const long long distance =
            std::llabs(static_cast<long long>(candidate_time) -
                       static_cast<long long>(now));

        if (best_distance < 0 || distance < best_distance) {
            best_distance = distance;
            best_time = candidate_time;
        }
    }

    if (best_distance < 0) {
        throw std::runtime_error("invalid calendar date");
    }

    std::tm result{};
    if (gmtime_r(&best_time, &result) == nullptr) {
        throw std::runtime_error("UTC transaction date conversion failed");
    }

    std::ostringstream out;
    out << std::put_time(&result, "%Y-%m-%d");
    return out.str();
}

std::string operation_for_request(const std::string& mti) {
    if (mti == "0100") return "AUTHORIZATION";
    if (mti == "0200") return "FINANCIAL";
    if (mti == "0220") return "ADVICE";
    if (mti == "0420") return "REVERSAL";
    return {};
}

bool is_financial_response(const std::string& mti) {
    return mti == "0110" || mti == "0210" ||
           mti == "0230" || mti == "0430";
}

void persist_request(Database& database, const ParsedMessage& message) {
    const std::string operation = operation_for_request(message.mti);
    if (operation.empty()) return;

    const std::string stan = field(message, 11);
    const std::string rrn = field(message, 37);
    const std::string day = transaction_day(field(message, 13));
    const std::string amount_text = field(message, 4);
    const std::string currency = field(message, 49);

    if (!is_digits(stan) || !is_digits(rrn) ||
        !is_digits(amount_text) || !is_digits(currency)) {
        throw std::runtime_error("invalid transaction field format");
    }

    const std::int64_t amount = std::stoll(amount_text);

    std::string merchant;
    if (has_field(message, 42)) {
        merchant = message.fields[42];
        while (!merchant.empty() && merchant.back() == ' ') {
            merchant.pop_back();
        }
    }

    auto transaction = database.begin_transaction();

    // A repeated request with the same correlation key and operation is
    // the same attempt; do not create another row.
    {
        auto existing = database.prepare(
            "SELECT id FROM transactions "
            "WHERE stan=:stan AND rrn=:rrn "
            "AND transaction_date=:day AND operation=:operation "
            "LIMIT 1");
        existing.bind(":stan", stan);
        existing.bind(":rrn", rrn);
        existing.bind(":day", day);
        existing.bind(":operation", operation);

        if (existing.step()) {
            transaction.commit();
            return;
        }
    }

    {
        auto insert = database.prepare(
            "INSERT INTO transactions ("
            "stan, rrn, transaction_date, merchant_ref, operation, "
            "amount_minor, currency, status, created_at"
            ") VALUES ("
            ":stan, :rrn, :day, :merchant, :operation, "
            ":amount, :currency, 'PENDING', :created"
            ")");

        insert.bind(":stan", stan);
        insert.bind(":rrn", rrn);
        insert.bind(":day", day);
        insert.bind(":merchant", merchant);
        insert.bind(":operation", operation);
        insert.bind(":amount", amount);
        insert.bind(":currency", currency);
        insert.bind(":created", utc_timestamp());
        insert.step();
    }

    transaction.commit();
}

void persist_response(Database& database, const ParsedMessage& message) {
    if (!is_financial_response(message.mti)) return;

    const std::string stan = field(message, 11);
    const std::string rrn = field(message, 37);
    const std::string day = transaction_day(field(message, 13));
    const std::string outcome = field(message, 39);

    if (!is_digits(stan) || !is_digits(rrn) ||
        outcome.size() != 2 || !is_digits(outcome)) {
        throw std::runtime_error("invalid response field format");
    }

    const std::string status = outcome == "00" ? "APPROVED" : "DECLINED";
    auto transaction = database.begin_transaction();

    std::int64_t transaction_id = 0;

    // Require exactly one pending match. Never guess if the correlation
    // key is ambiguous.
    {
        auto find = database.prepare(
            "SELECT id FROM transactions "
            "WHERE stan=:stan AND rrn=:rrn "
            "AND transaction_date=:day AND status='PENDING' "
            "ORDER BY id");

        find.bind(":stan", stan);
        find.bind(":rrn", rrn);
        find.bind(":day", day);

        if (!find.step()) {
            transaction.commit();
            return;
        }

        transaction_id = find.column_int64(0);

        if (find.step()) {
            log("Ambiguous ISO8583 response correlation; response not persisted");
            transaction.commit();
            return;
        }
    }

    {
        auto update = database.prepare(
            "UPDATE transactions SET "
            "outcome_code=:outcome, status=:status, completed_at=:completed "
            "WHERE id=:id AND status='PENDING'");

        update.bind(":outcome", outcome);
        update.bind(":status", status);
        update.bind(":completed", utc_timestamp());
        update.bind(":id", transaction_id);
        update.step();

        if (database.changes() != 1) {
            transaction.commit();
            return;
        }
    }

    transaction.commit();
}

} // namespace

Session::Session(asio::io_context& io,
                 tcp::endpoint destination,
                 const std::string& database_path)
    : client_(io),
      authorizer_(io),
      destination_(destination),
      database_(database_path) {}

tcp::socket& Session::client() {
    return client_;
}

void Session::start() {
    boost::system::error_code error;
    authorizer_.connect(destination_, error);
    if (error) {
        log("Authorizer connection failed: " + error.message());
        stop();
        return;
    }

    read_client();
    read_authorizer();
}

void Session::inspect_client_bytes(const char* data, std::size_t size) {
    client_inspection_.append(data, size);

    while (client_inspection_.size() >= 2) {
        const auto* bytes =
            reinterpret_cast<const unsigned char*>(client_inspection_.data());

        const std::size_t payload_size =
            (static_cast<std::size_t>(bytes[0]) << 8) |
             static_cast<std::size_t>(bytes[1]);

        if (client_inspection_.size() < payload_size + 2) {
            return;
        }

        const std::string payload =
            client_inspection_.substr(2, payload_size);

        client_inspection_.erase(0, payload_size + 2);
        process_frame(payload, true);
    }
}

void Session::inspect_authorizer_bytes(const char* data, std::size_t size) {
    authorizer_inspection_.append(data, size);

    while (authorizer_inspection_.size() >= 2) {
        const auto* bytes =
            reinterpret_cast<const unsigned char*>(authorizer_inspection_.data());

        const std::size_t payload_size =
            (static_cast<std::size_t>(bytes[0]) << 8) |
             static_cast<std::size_t>(bytes[1]);

        if (authorizer_inspection_.size() < payload_size + 2) {
            return;
        }

        const std::string payload =
            authorizer_inspection_.substr(2, payload_size);

        authorizer_inspection_.erase(0, payload_size + 2);
        process_frame(payload, false);
    }
}

void Session::process_frame(const std::string& payload, bool from_client) {
    try {
        Iso8583Parser parser;
        const ParsedMessage message = parser.parse(payload);

        log("ISO8583 MTI=" + message.mti);

        // Only the four supported request MTIs and their responses are
        // financial events. Network management messages are ignored.
        if (from_client) {
            if (!operation_for_request(message.mti).empty()) {
                persist_request(database_, message);
            }
        } else if (is_financial_response(message.mti)) {
            persist_response(database_, message);
        }
    } catch (const ParseError&) {
        log("unparsed ISO8583 frame");
    } catch (const std::exception&) {
        // Database errors and invalid business fields must never interrupt
        // transparent forwarding or expose payment data in logs.
        log("ISO8583 persistence operation failed");
    }
}

void Session::read_client() {
    auto self = shared_from_this();

    client_.async_read_some(asio::buffer(to_authorizer_),
        [self](const boost::system::error_code& error, std::size_t bytes) {
            if (self->stopped_) return;

            if (error == asio::error::eof) {
                self->client_eof_ = true;
                self->half_close(self->authorizer_);
                self->finish_if_done();
            } else if (error) {
                self->stop();
            } else {
                // Inspect a copy; forward the original bytes unchanged.
                self->inspect_client_bytes(self->to_authorizer_.data(), bytes);

                asio::async_write(
                    self->authorizer_,
                    asio::buffer(self->to_authorizer_.data(), bytes),
                    [self](const boost::system::error_code& write_error,
                           std::size_t) {
                        if (write_error) self->stop();
                        else if (!self->stopped_) self->read_client();
                    });
            }
        });
}

void Session::read_authorizer() {
    auto self = shared_from_this();

    authorizer_.async_read_some(asio::buffer(to_client_),
        [self](const boost::system::error_code& error, std::size_t bytes) {
            if (self->stopped_) return;

            if (error == asio::error::eof) {
                self->authorizer_eof_ = true;
                self->half_close(self->client_);
                self->finish_if_done();
            } else if (error) {
                self->stop();
            } else {
                self->inspect_authorizer_bytes(self->to_client_.data(), bytes);

                asio::async_write(
                    self->client_,
                    asio::buffer(self->to_client_.data(), bytes),
                    [self](const boost::system::error_code& write_error,
                           std::size_t) {
                        if (write_error) self->stop();
                        else if (!self->stopped_) self->read_authorizer();
                    });
            }
        });
}

void Session::half_close(tcp::socket& socket) {
    boost::system::error_code ignored;
    socket.shutdown(tcp::socket::shutdown_send, ignored);
}

void Session::finish_if_done() {
    if (client_eof_ && authorizer_eof_) {
        stop();
    }
}

void Session::stop() {
    if (stopped_) return;

    stopped_ = true;
    boost::system::error_code ignored;
    client_.close(ignored);
    authorizer_.close(ignored);
}

void serve_client(tcp::socket::native_handle_type fd,
                  tcp::endpoint destination,
                  const std::string& database_path) {
    try {
        asio::io_context io;
        auto session =
            std::make_shared<Session>(io, destination, database_path);

        boost::system::error_code error;
        session->client().assign(tcp::v4(), fd, error);

        if (error) {
            ::close(fd);
            throw std::runtime_error(
                "Socket assignment: " + error.message());
        }

        session->start();
        io.run();
    } catch (const std::exception& error) {
        log(std::string("Session failure: ") + error.what());
    }
}

} // namespace payment_gateway