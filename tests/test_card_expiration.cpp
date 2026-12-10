#include "card_expiration.hpp"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

using payment_gateway::CardExpirationResult;
using payment_gateway::ParsedMessage;
using payment_gateway::validate_card_expiration;

namespace {
int failures = 0;

ParsedMessage make_message(const std::string& mti,
                           bool has_de13 = true,
                           const std::string& de13 = "0630",
                           bool has_de14 = true,
                           const std::string& de14 = "2606",
                           const std::string& de3 = "000000") {
    ParsedMessage message{};
    message.mti = mti;
    message.present[3] = true;
    message.fields[3] = de3;
    message.present[13] = has_de13;
    message.fields[13] = de13;
    message.present[14] = has_de14;
    message.fields[14] = de14;
    return message;
}

void expect(const char* name, CardExpirationResult actual,
            CardExpirationResult expected) {
    if (actual != expected) {
        std::cerr << "FAIL " << name << '\n';
        ++failures;
    } else {
        std::cout << "PASS " << name << '\n';
    }
}
}

int main() {
    constexpr int year = 2026; // Fixed year: tests do not depend on today's date.

    expect("0100 valid through last day of expiration month",
           validate_card_expiration(make_message("0100", true, "0630", true, "2606"), year),
           CardExpirationResult::valid);
    expect("0200 also receives expiration validation",
           validate_card_expiration(make_message("0200", true, "0630", true, "2606", "310000"), year),
           CardExpirationResult::valid);
    expect("authorization request MTI origin variant is still applicable",
           validate_card_expiration(make_message("0101", true, "0701", true, "2606"), year),
           CardExpirationResult::expired);
    expect("financial request MTI origin variant is still applicable",
           validate_card_expiration(make_message("0201", true, "0701", true, "2606"), year),
           CardExpirationResult::expired);
    expect("processing code does not change applicability",
           validate_card_expiration(make_message("0200", true, "0630", true, "2605", "000000"), year),
           CardExpirationResult::expired);
    expect("first day after expiration month is expired",
           validate_card_expiration(make_message("0100", true, "0701", true, "2606"), year),
           CardExpirationResult::expired);
    expect("next expiration year remains valid",
           validate_card_expiration(make_message("0200", true, "1201", true, "2701"), year),
           CardExpirationResult::valid);
    expect("expiration in previous year is expired",
           validate_card_expiration(make_message("0100", true, "0101", true, "2512"), year),
           CardExpirationResult::expired);
    expect("last day of December remains valid",
           validate_card_expiration(make_message("0200", true, "1231", true, "2612"), year),
           CardExpirationResult::valid);
    expect("missing DE13 is format error when DE14 is present",
           validate_card_expiration(make_message("0100", false, "", true, "2606"), year),
           CardExpirationResult::format_error);
    expect("invalid calendar date is format error",
           validate_card_expiration(make_message("0100", true, "0230", true, "2606"), year),
           CardExpirationResult::format_error);
    expect("DE13 non-digit is format error",
           validate_card_expiration(make_message("0100", true, "06A0", true, "2606"), year),
           CardExpirationResult::format_error);
    expect("DE13 wrong length is format error",
           validate_card_expiration(make_message("0100", true, "630", true, "2606"), year),
           CardExpirationResult::format_error);
    expect("DE13 month 00 is format error",
           validate_card_expiration(make_message("0100", true, "0031", true, "2606"), year),
           CardExpirationResult::format_error);
    expect("DE13 month 13 is format error",
           validate_card_expiration(make_message("0100", true, "1301", true, "2606"), year),
           CardExpirationResult::format_error);
    expect("February 29 invalid in non-leap year",
           validate_card_expiration(make_message("0200", true, "0229", true, "2602"), year),
           CardExpirationResult::format_error);
    expect("February 29 valid in leap year",
           validate_card_expiration(make_message("0200", true, "0229", true, "2402"), 2024),
           CardExpirationResult::valid);
    expect("DE14 non-digit is format error",
           validate_card_expiration(make_message("0100", true, "0630", true, "26A6"), year),
           CardExpirationResult::format_error);
    expect("DE14 too short is format error",
           validate_card_expiration(make_message("0100", true, "0630", true, "260"), year),
           CardExpirationResult::format_error);
    expect("DE14 too long is format error",
           validate_card_expiration(make_message("0100", true, "0630", true, "26060"), year),
           CardExpirationResult::format_error);
    expect("DE14 month 00 is format error",
           validate_card_expiration(make_message("0100", true, "0630", true, "2600"), year),
           CardExpirationResult::format_error);
    expect("DE14 month 13 is format error",
           validate_card_expiration(make_message("0100", true, "0630", true, "2613"), year),
           CardExpirationResult::format_error);
    expect("request without DE14 preserves existing behavior",
           validate_card_expiration(make_message("0100", true, "0230", false, ""), year),
           CardExpirationResult::not_applicable);
    expect("authorization response exempt",
           validate_card_expiration(make_message("0110", true, "0701", true, "2606"), year),
           CardExpirationResult::not_applicable);
    expect("financial response exempt",
           validate_card_expiration(make_message("0210", true, "0701", true, "2606"), year),
           CardExpirationResult::not_applicable);
    expect("financial advice exempt",
           validate_card_expiration(make_message("0220", true, "0701", true, "2606"), year),
           CardExpirationResult::not_applicable);
    expect("reversal request exempt",
           validate_card_expiration(make_message("0400", true, "0701", true, "2606"), year),
           CardExpirationResult::not_applicable);
    expect("reversal advice exempt",
           validate_card_expiration(make_message("0420", true, "0701", true, "2606"), year),
           CardExpirationResult::not_applicable);

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "All card-expiration tests passed\n";
    return EXIT_SUCCESS;
}
