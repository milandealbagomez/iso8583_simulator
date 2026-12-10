#pragma once

#include "iso8583_parser.hpp"

namespace payment_gateway {

enum class CardExpirationResult {
    not_applicable,
    valid,
    format_error,
    expired
};

// utc_receipt_year must be the UTC calendar year captured when the gateway
// received this request. Supplying it explicitly keeps the rule deterministic
// and makes the unit tests independent of the machine's current date.
CardExpirationResult validate_card_expiration(const ParsedMessage& message,
                                              int utc_receipt_year);

} // namespace payment_gateway
