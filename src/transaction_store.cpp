#include "transaction_store.hpp"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <cstdlib>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>

namespace payment_gateway {
namespace {

std::string required_field( const ParsedMessage& message, std::size_t de) {
    if (de >= message.present.size() || !message.present[de]) {
        throw DatabaseError("REQUIRED_FIELD: field absent");
    }
    return message.fields[de];
}


bool is_digits(const std::string& value) {
    return !value.empty() &&
        std::all_of(
            value.begin(),
            value.end(),
            [](unsigned char c) {
                return std::isdigit(c) != 0;
            }
        );
}


std::string optional_field(
    const ParsedMessage& message,
    std::size_t de
) {
    if (de >= message.present.size() || !message.present[de]) {
        return {};
    }

    return message.fields[de];
}


std::string trim_right_spaces(std::string value) {
    while (!value.empty() && value.back() == ' ') {
        value.pop_back();
    }

    return value;
}


std::string utc_timestamp() {
    const std::time_t now = std::time(nullptr);

    std::tm utc{};
    if (gmtime_r(&now, &utc) == nullptr) {
        throw DatabaseError("Could not obtain UTC timestamp");
    }

    char buffer[32]{};

    if (std::strftime(
            buffer,
            sizeof(buffer),
            "%Y-%m-%dT%H:%M:%SZ",
            &utc
        ) == 0) {
        throw DatabaseError("Could not format UTC timestamp");
    }

    return buffer;
}


// DE13 contains MMDD. Select the valid calendar date closest to
// today's UTC date from the current, previous, and following year.
// This handles transactions near a year boundary.
std::string transaction_date_from_mmdd(const std::string& mmdd) {
    if (mmdd.size() != 4 || !is_digits(mmdd)) {
        throw DatabaseError("Invalid transaction date field");
    }

    const int month = std::stoi(mmdd.substr(0, 2));
    const int day = std::stoi(mmdd.substr(2, 2));

    if (month < 1 || month > 12 || day < 1 || day > 31) {
        throw DatabaseError("Invalid transaction date field");
    }

    const std::time_t now = std::time(nullptr);

    std::tm current{};
    if (gmtime_r(&now, &current) == nullptr) {
        throw DatabaseError("Could not obtain current UTC date");
    }

    const int current_year = current.tm_year + 1900;

    bool found = false;
    std::time_t best_time = 0;
    double best_distance = 0;

    for (int year = current_year - 1; year <= current_year + 1; ++year) {
        std::tm candidate{};
        candidate.tm_year = year - 1900;
        candidate.tm_mon = month - 1;
        candidate.tm_mday = day;
        candidate.tm_hour = 12;

        const std::time_t candidate_time = timegm(&candidate);

        std::tm verified{};
        if (gmtime_r(&candidate_time, &verified) == nullptr) {
            continue;
        }

        // Reject dates normalized by timegm(), such as February 31.
        if (verified.tm_year + 1900 != year ||
            verified.tm_mon + 1 != month ||
            verified.tm_mday != day) {
            continue;
        }

        const double distance = std::abs(
            std::difftime(candidate_time, now)
        );

        if (!found || distance < best_distance) {
            found = true;
            best_time = candidate_time;
            best_distance = distance;
        }
    }

    if (!found) {
        throw DatabaseError("Invalid calendar date in DE13");
    }

    std::tm result{};
    if (gmtime_r(&best_time, &result) == nullptr) {
        throw DatabaseError("Could not convert transaction date");
    }

    char buffer[16]{};

    if (std::strftime(
            buffer,
            sizeof(buffer),
            "%Y-%m-%d",
            &result
        ) == 0) {
        throw DatabaseError("Could not format transaction date");
    }

    return buffer;
}


std::string operation_for_mti(const std::string& mti) {
    if (mti == "0100" || mti == "0110") return "AUTHORIZATION";
    if (mti == "0200" || mti == "0210") return "FINANCIAL";
    if (mti == "0220" || mti == "0230") return "ADVICE";
    if (mti == "0420" || mti == "0430") return "REVERSAL";

    return {};
}


bool is_request_mti(const std::string& mti) {
    return mti == "0100" ||
           mti == "0200" ||
           mti == "0220" ||
           mti == "0420";
}

bool is_response_mti(const std::string& mti) {
    return mti == "0110" ||
           mti == "0210" ||
           mti == "0230" ||
           mti == "0430";
}


std::int64_t amount_from_de4(const std::string& amount) {
    if (!is_digits(amount)) {
        throw DatabaseError("Invalid amount field");
    }

    try {
        return std::stoll(amount);
    } catch (const std::exception&) {
        throw DatabaseError("Amount field is out of range");
    }
}

} // namespace


TransactionStore::TransactionStore(const std::string& database_path)
    : database_(database_path) {
    database_.execute_trusted("PRAGMA foreign_keys = ON");
}


void TransactionStore::observe(const ParsedMessage& message) {
    const std::string operation = operation_for_mti(message.mti);

    if (operation.empty()) {
        return;
    }

    if (is_request_mti(message.mti)) {
        insert_request(message, operation);
    } else if (is_response_mti(message.mti)) {
        update_response(message, operation);
    }
}


void TransactionStore::insert_request(
    const ParsedMessage& message,
    const std::string& operation
) {
    const std::string stan = required_field(message, 11);
    const std::string rrn = required_field(message, 37);
    const std::string day = transaction_date_from_mmdd(
        required_field(message, 13)
    );

    if (!is_digits(stan) || !is_digits(rrn)) {
        throw DatabaseError("Invalid transaction correlation fields");
    }

    const std::string merchant = trim_right_spaces(
        optional_field(message, 42)
    );

    const std::string amount_text = optional_field(message, 4);
    const std::string currency = optional_field(message, 49);

    const std::string created = utc_timestamp();

    auto transaction = database_.begin_transaction();

    bool already_exists = false;

    {
        auto lookup = database_.prepare(
            "SELECT id FROM transactions "
            "WHERE stan = :stan "
            "AND rrn = :rrn "
            "AND transaction_date = :day "
            "AND operation = :operation "
            "LIMIT 1"
        );

        lookup.bind(":stan", stan);
        lookup.bind(":rrn", rrn);
        lookup.bind(":day", day);
        lookup.bind(":operation", operation);

        already_exists = lookup.step();
    }

    if (already_exists) {
        transaction.rollback();
        return;
    }

    {
        auto insert = database_.prepare(
            "INSERT INTO transactions ("
            "stan, rrn, transaction_date, cardholder_ref, "
            "merchant_ref, operation, amount_minor, currency, "
            "status, created_at"
            ") VALUES ("
            ":stan, :rrn, :day, NULL, "
            ":merchant, :operation, :amount, :currency, "
            "'PENDING', :created"
            ")"
        );

        insert.bind(":stan", stan);
        insert.bind(":rrn", rrn);
        insert.bind(":day", day);
        insert.bind(":operation", operation);
        insert.bind(":created", created);

        if (merchant.empty()) {
            insert.bind_null(
                sqlite3_bind_parameter_index(
                    nullptr,
                    ":merchant"
                )
            );
        } else {
            insert.bind(":merchant", merchant);
        }

        if (amount_text.empty()) {
            insert.bind_null(
                sqlite3_bind_parameter_index(
                    nullptr,
                    ":amount"
                )
            );
        } else {
            insert.bind(
                ":amount",
                amount_from_de4(amount_text)
            );
        }

        if (currency.empty()) {
            insert.bind_null(
                sqlite3_bind_parameter_index(
                    nullptr,
                    ":currency"
                )
            );
        } else {
            insert.bind(":currency", currency);
        }

        insert.step();

        if (database_.changes() != 1) {
            throw DatabaseError("Transaction insert did not create one row");
        }
    }

    transaction.commit();
}


void TransactionStore::update_response(
    const ParsedMessage& message,
    const std::string& operation
) {
    const std::string stan = required_field(message, 11);
    const std::string rrn = required_field(message, 37);
    const std::string day = transaction_date_from_mmdd(
        required_field(message, 13)
    );
    const std::string outcome = required_field(message, 39);

    if (!is_digits(stan) || !is_digits(rrn) || !is_digits(outcome)) {
        throw DatabaseError("Invalid response correlation or outcome fields");
    }

    const std::string status =
        outcome == "00" ? "APPROVED" : "DECLINED";

    const std::string completed = utc_timestamp();

    auto transaction = database_.begin_transaction();

    {
        auto update = database_.prepare(
            "UPDATE transactions "
            "SET status = :status, "
            "outcome_code = :outcome, "
            "completed_at = :completed "
            "WHERE id = ("
                "SELECT id FROM transactions "
                "WHERE stan = :stan "
                "AND rrn = :rrn "
                "AND transaction_date = :day "
                "AND operation = :operation "
                "AND status = 'PENDING' "
                "ORDER BY id DESC "
                "LIMIT 1"
            ")"
        );

        update.bind(":status", status);
        update.bind(":outcome", outcome);
        update.bind(":completed", completed);
        update.bind(":stan", stan);
        update.bind(":rrn", rrn);
        update.bind(":day", day);
        update.bind(":operation", operation);

        update.step();
    }

    // A response with no matching pending request is ignored.
    // A duplicate response cannot overwrite an already completed row.
    transaction.commit();
}

} // namespace payment_gateway