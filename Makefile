CXX = g++
CXXFLAGS = -std=c++17 -Wall -Wextra -Wpedantic -O2 -pthread

TARGET = tests_results/gateway
SOURCE = gateway.cpp

all: $(TARGET)

$(TARGET): $(SOURCE) logger.hpp
	mkdir -p tests_results
	$(CXX) $(CXXFLAGS) $(SOURCE) -o $(TARGET)

clean:
	rm -f $(TARGET) ./gateway

.PHONY: all clean
