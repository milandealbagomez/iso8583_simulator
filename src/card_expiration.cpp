#include "card_expiration.hpp"

#include <algorithm>
#include <string>

namespace payment_gateway {
namespace {
bool digits_only(const std::string& value) {
    return !value.empty() &&
        std::all_of(value.begin(), value.end(), [](unsigned char c) {
            return c >= '0' && c <= '9';
        });
}

bool is_leap_year(int year) {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

int days_in_month(int year, int month) {
    static constexpr int days[] = {0,31,28,31,30,31,30,31,31,30,31,30,31};
    if (month < 1 || month > 12) return 0;
    if (month == 2 && is_leap_year(year)) return 29;
    return days[month];
}

bool is_applicable_transaction_request(const ParsedMessage& message) {
    if (message.mti.size() != 4 || message.mti[2] != '0') return false;

    // ISO 8583 MTI class 1 = authorization, class 2 = financial.
    // The third digit 0 is a request. Advice (function 2), responses,
    // reversal class 4, and non-transaction message classes are excluded.
    const char message_class = message.mti[1];
    return message_class == '1' || message_class == '2';
}
} // namespace

CardExpirationResult validate_card_expiration(const ParsedMessage& message,
                                              int utc_receipt_year) {
    if (!is_applicable_transaction_request(message) || !message.present[14])
        return CardExpirationResult::not_applicable;

    // RB-01 applies only when DE14 is present. DE13 becomes mandatory in
    // this situation; requests without DE14 retain their existing behavior.
    if (!message.present[13]) return CardExpirationResult::format_error;

    const std::string& transaction_date = message.fields[13];
    const std::string& expiration_date = message.fields[14];
    if (transaction_date.size() != 4 || !digits_only(transaction_date))
        return CardExpirationResult::format_error;
    if (expiration_date.size() != 4 || !digits_only(expiration_date))
        return CardExpirationResult::format_error;

    const int transaction_month = (transaction_date[0] - '0') * 10 +
                                  (transaction_date[1] - '0');
    const int transaction_day = (transaction_date[2] - '0') * 10 +
                                (transaction_date[3] - '0');
    if (transaction_month < 1 || transaction_month > 12 ||
        transaction_day < 1 ||
        transaction_day > days_in_month(utc_receipt_year, transaction_month))
        return CardExpirationResult::format_error;

    const int expiration_year = 2000 +
        (expiration_date[0] - '0') * 10 + (expiration_date[1] - '0');
    const int expiration_month = (expiration_date[2] - '0') * 10 +
                                 (expiration_date[3] - '0');
    if (expiration_month < 1 || expiration_month > 12)
        return CardExpirationResult::format_error;

    // A card is valid for every day in its expiration month. It expires only
    // when the transaction month is later than the expiration month.
    if (expiration_year < utc_receipt_year ||
        (expiration_year == utc_receipt_year &&
         expiration_month < transaction_month))
        return CardExpirationResult::expired;

    return CardExpirationResult::valid;
}

} // namespace payment_gateway
