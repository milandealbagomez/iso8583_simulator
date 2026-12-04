#pragma once

// Include both DB & parser
#include "database.hpp"
#include "iso8583_parser.hpp"

#include <string>

namespace payment_gateway {

// Manage transaction storage in DB
class TransactionStore {
public:
    explicit TransactionStore(const std::string& database_path); // Initialize using DB path
    void observe(const ParsedMessage& message); // Process parsed message, store/update transaction data

private:
    void insert_request( const ParsedMessage& message, const std::string& operation ); // Insert request
    void update_response( const ParsedMessage& message, const std::string& operation ); // Update response
    Database database_; // DB connection used to store transaction data
};

}