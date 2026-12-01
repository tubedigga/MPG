# Host unit tests (no JUCE / device deps).
CXX ?= g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -Werror -I../../src
SRC_ROOT := ../../src/sample_glitch

.PHONY: all clean
all: test_card_roots test_sample_io
	./test_card_roots
	./test_sample_io

test_card_roots: test_card_roots.cpp $(SRC_ROOT)/card_roots.cpp
	$(CXX) $(CXXFLAGS) -o $@ test_card_roots.cpp $(SRC_ROOT)/card_roots.cpp

test_sample_io: test_sample_io.cpp $(SRC_ROOT)/sample_io.cpp
	$(CXX) $(CXXFLAGS) -o $@ test_sample_io.cpp $(SRC_ROOT)/sample_io.cpp

clean:
	rm -f test_card_roots test_sample_io
