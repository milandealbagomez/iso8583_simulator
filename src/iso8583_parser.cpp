#include "iso8583_parser.hpp"

#include <utility>
#include <cctype>
#include <algorithm>

namespace payment_gateway {

Iso8583Parser::Iso8583Parser(FieldTable fields) : fields_(std::move(fields)) {}

Iso8583Parser::FieldTable Iso8583Parser::nibss_fields() {
    FieldTable table{};

    // FIXED
    table[3] = {FieldFormat::fixed, 6};
    table[4]  = {FieldFormat::fixed, 12};
    table[7]  = {FieldFormat::fixed, 10};
    table[11] = {FieldFormat::fixed, 6};
    table[12] = {FieldFormat::fixed, 6};
    table[13] = {FieldFormat::fixed, 4};
    table[14] = {FieldFormat::fixed, 4};
    table[18] = {FieldFormat::fixed, 4};
    table[22] = {FieldFormat::fixed, 3};
    table[25] = {FieldFormat::fixed, 2};
    table[37] = {FieldFormat::fixed, 12};
    table[39] = {FieldFormat::fixed, 2};
    table[41] = {FieldFormat::fixed, 8};
    table[42] = {FieldFormat::fixed, 15};
    table[49] = {FieldFormat::fixed, 3};

    // LLVAR
    table[2] = {FieldFormat::llvar, 19};
    table[32] = {FieldFormat::llvar, 11};
    table[35] = {FieldFormat::llvar, 37};

    // LLLVAR
    table[55]  = {FieldFormat::lllvar, 510};
    table[123] = {FieldFormat::lllvar, 15};
    
    // LLLLVAR
    table[63]  = {FieldFormat::llllvar, 9999};
    table[124] = {FieldFormat::llllvar, 9999};

    return table;
}

std::string Iso8583Parser::parse_fixed(const std::string& wire, std::size_t& offset, std::size_t length) {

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

std::string Iso8583Parser::parse_llvar(const std::string& wire, std::size_t& offset, std::size_t maximum) {
    return variable_helper(wire, offset, maximum, 2, "LLVAR");
}

std::string Iso8583Parser::parse_lllvar(const std::string& wire, std::size_t& offset, std::size_t maximum) {
    return variable_helper(wire, offset, maximum, 3, "LLLVAR");
}

std::string Iso8583Parser::parse_llllvar(const std::string& wire, std::size_t& offset, std::size_t maximum) {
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


Iso8583Parser::PresenceMap Iso8583Parser::parse_bitmaps(const std::string& wire, std::size_t& offset) {

    PresenceMap present_data_elements{}; // Store present data elements
    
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

    return present_data_elements; // Return present data elements
}

ParsedMessage Iso8583Parser::parse(const std::string& payload) const {
    
    // 1. Extract exactly 4 bytes of MTI
    ParsedMessage message{};
    std::size_t offset = 0;
    message.mti = parse_fixed(payload, offset, 4);

    // 2. Decode bitmap(s)
    PresenceMap present_data_elements = parse_bitmaps(payload, offset);

    // 3. Lookup DEs
    for (std::size_t de = 2; de < fields_.size(); ++de) {

        // Skip DEs not present in bitmap
        if (!present_data_elements[de]) { continue; }

        // 4. Reject unsupported & unconfigured Data Elements
        const FieldSpec& spec = fields_[de];
        if (spec.format == FieldFormat::unused) { throw ParseError(
            "PARSE: Unsupported Data Element " + std::to_string(de)
            );
        }

        // 5. Parse according to the configured field format
        switch (spec.format) {
            case FieldFormat::fixed: message.fields[de] = parse_fixed(payload, offset, spec.maximum); break;
            case FieldFormat::llvar: message.fields[de] = parse_llvar(payload, offset, spec.maximum); break;
            case FieldFormat::lllvar: message.fields[de] = parse_lllvar(payload, offset, spec.maximum); break;
            case FieldFormat::llllvar: message.fields[de] = parse_llllvar(payload, offset, spec.maximum); break;
            case FieldFormat::unused: throw ParseError("PARSE: Unsupported Data Element " + std::to_string(de));
        }

        // Mark the field present, including zero-length variable fields
        message.present[de] = true;
    }

    // 6. Reject extra bytes after the last Data Element
    if (offset != payload.size()) { throw ParseError("PARSE: Extra bytes after last data element"); }

    // 7. Return only after entire message validation
    return message;
}

// Shared helper for LLVAR, LLLVAR & LLLLVAR
std::string Iso8583Parser::variable_helper(const std::string& wire, std::size_t& offset, std::size_t maximum, std::size_t length_digits, const char* name) {
    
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

    if (actual_length == 0) { return {}; } // 0, 00, 000 are valid for variable length fields
    return parse_fixed(wire, offset, actual_length); // Parse the variable length field
}

} // namespace payment_gateway
