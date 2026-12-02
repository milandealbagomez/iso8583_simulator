#include "iso8583_parser.hpp"

#include <utility>
#include <cctype>
#include <algorithm>

namespace payment_gateway {

Iso8583Parser::Iso8583Parser(FieldTable fields)
    : fields_(std::move(fields)) {}

Iso8583Parser::FieldTable Iso8583Parser::nibss_fields() {
    FieldTable table{};

    // TODO 4: Describe the supported NIBSS Data Elements.
    // Example syntax (check the specification before entering a DE):
    // table[3] = {FieldFormat::fixed, 6};
    // For FIXED, 'maximum' is the exact field width.
    // For LLVAR/LLLVAR, 'maximum' is the largest allowed data length.

    return table;
}

std::string Iso8583Parser::parse_fixed(const std::string& wire,
                                       std::size_t& offset,
                                       std::size_t length) {

    // Validate offset inside wire size
    if (offset > wire.size()) { throw ParseError("PARSE_FIXED: Offset outside wire size"); }

    // Validate offset + length inside wire size
    if (length > wire.size() - offset) { throw ParseError("PARSE_FIXED: Offset + length outside wire size"); }

    // Extract the substring
    std::string result = wire.substr(offset, length);

    // Validate substring not empty
    if (result.empty()) { throw ParseError("PARSE_FIXED: Empty substring"); }

    // Advance the offset and return substring
    offset += length; return result;

}

std::string Iso8583Parser::parse_llvar(const std::string& wire,
                                       std::size_t& offset,
                                       std::size_t maximum) {
    return variable_helper(wire, offset, maximum, 2, "LLVAR");

}

std::string Iso8583Parser::parse_lllvar(const std::string& wire,
                                        std::size_t& offset,
                                        std::size_t maximum) {
    return variable_helper(wire, offset, maximum, 3, "LLLVAR");
}

std::string Iso8583Parser::parse_llllvar(const std::string& wire,
                                        std::size_t& offset,
                                        std::size_t maximum) {
    return variable_helper(wire, offset, maximum, 4, "LLLLVAR");
}


// Hex character to nibble helper
int bitmap_nibble(char character) {
    // Substract letter value ('4'-'0' = 52-48 = 4)
    if (character >= '0' && character <= '9') return character - '0';
    if (character >= 'A' && character <= 'F') return character - 'A' + 10;
    if (character >= 'a' && character <= 'f') return character - 'a' + 10;
    throw ParseError("PARSE_BITMAPS: Non-hex bitmap character");
}

// Record bitmap helper
void record_bitmap(const std::string& hex,
                    int first_data_element,
                    Iso8583Parser::PresenceMap& present_data_elements) {

    const int weights[] = {8, 4, 2, 1}; // Position weights

    // Iterate through hex characters
    for (std::size_t character_index = 0; character_index < hex.size(); ++character_index) {
        
        // Convert to nibbles
        int nibble = bitmap_nibble(hex[character_index]);

        // Iterate through 4 bits (for each hex character)
        for (int bit = 0; bit < 4; ++bit) {
            if ((nibble & weights[bit]) == 0) continue; // DE not present

            // Start at 1, each hex * 4 (bits), and add current bit
            int data_element = first_data_element
                             + static_cast<int>(character_index) * 4
                             + bit;

            // Bit 1 only means "a secondary bitmap follows". It is not DE1.
            if (data_element == 1) continue;

            // Data elements marked as present in presence table
            present_data_elements[static_cast<std::size_t>(data_element)] = true;
        }
    }
}


Iso8583Parser::PresenceMap Iso8583Parser::parse_bitmaps(
    const std::string& wire, std::size_t& offset) {

    // Store present data elements
    PresenceMap present_data_elements{};
    
    // Read primary bitmap (16 ASCII-hex characters)
    std::string primary_bitmap = parse_fixed(wire, offset, 16);
    record_bitmap(primary_bitmap, 1, present_data_elements);

    // Leftmost bit of the primary bitmap: hex 8, 9, or A–F.
    bool has_secondary = (bitmap_nibble(primary_bitmap[0]) & 8) != 0;
    if (has_secondary) {
        // Secondary bitmap (DE 65 to 128).
        std::string secondary_bitmap = parse_fixed(wire, offset, 16);
        record_bitmap(secondary_bitmap, 65, present_data_elements);
    }

    // Return present data elements
    return present_data_elements;   
}

ParsedMessage Iso8583Parser::parse(const std::string& payload) const {
    // TODO 5:
    // 1. Extract exactly four bytes of MTI.
    // 2. Decode bitmap(s).
    // 3. For each present DE, look up fields_[de].
    // 4. Dispatch to FIXED, LLVAR or LLLVAR.
    // 5. Reject unsupported DEs and extra bytes after the last field.
    // 6. Return only a complete ParsedMessage.
    (void)payload;
    throw ParseError("TODO: parse");
}

std::string Iso8583Parser::variable_helper(const std::string& wire,
                                            std::size_t& offset,
                                            std::size_t maximum,
                                            std::size_t length_digits,
                                            const char* name) {
    // Read length prefix
    std::string length_prefix = parse_fixed(wire, offset, length_digits);

    // Validate length prefix is digits only
    if (!std::all_of(length_prefix.begin(), length_prefix.end(),
                     [](unsigned char c) { return std::isdigit(c) != 0; })) {
        throw ParseError(std::string("PARSE_") + name + ": Non-digit length prefix");
    }

    // Validate length prefix does not exceed maximum
    std::size_t actual_length = static_cast<std::size_t>(std::stoi(length_prefix));
    if (actual_length > maximum) {
        throw ParseError(std::string("PARSE_") + name + ": Length prefix exceeds maximum");
    }

    // 0, 00, 000 are valid for variable length fields
    if (actual_length == 0) {
        return {};
    }

    // Parse the variable length field
    return parse_fixed(wire, offset, actual_length);
}

} // namespace payment_gateway
