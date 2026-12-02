# Host unit tests (no JUCE / device deps).
CXX ?= g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -Werror -pthread -I../../src
SRC_ROOT := ../../src/sample_glitch
ENGINE_SRC := $(SRC_ROOT)/engine.cpp $(SRC_ROOT)/sample_io.cpp $(SRC_ROOT)/card_roots.cpp

.PHONY: all clean
all: test_card_roots test_sample_io test_seq_mode
	./test_card_roots
	./test_sample_io
	# 16-pad Engine is ~2.5MB; raise stack so host tests can keep stack Engines.
	ulimit -s 65536 && ./test_seq_mode

test_card_roots: test_card_roots.cpp $(SRC_ROOT)/card_roots.cpp
	$(CXX) $(CXXFLAGS) -o $@ test_card_roots.cpp $(SRC_ROOT)/card_roots.cpp

test_sample_io: test_sample_io.cpp $(SRC_ROOT)/sample_io.cpp
	$(CXX) $(CXXFLAGS) -o $@ test_sample_io.cpp $(SRC_ROOT)/sample_io.cpp

test_seq_mode: test_seq_mode.cpp $(ENGINE_SRC)
	$(CXX) $(CXXFLAGS) -o $@ test_seq_mode.cpp $(ENGINE_SRC)

clean:
	rm -f test_card_roots test_sample_io test_seq_mode
