CXX = g++
CXXFLAGS = -O3 -std=c++20 -mclflushopt -Wall -Wextra
LDLIBS = -lnuma

ifdef CXL
CXXFLAGS += -DUSE_CXL
endif

ifdef PLACEMENT
CXXFLAGS += -DPLACEMENT=$(PLACEMENT)
endif

ifdef HOT_FIRST
CXXFLAGS += -DHOT_FIRST=$(HOT_FIRST)
endif

bin/bench: bench.cpp table.hpp ../common.hpp ../ycsb/trace.hpp
	@mkdir -p bin
	$(CXX) $(CXXFLAGS) -o $@ $< $(LDLIBS)

clean:
	rm -rf bin

.PHONY: clean
