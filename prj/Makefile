CXX = g++
CXXFLAGS = -O3 -std=c++20 -mclflushopt -Wall -Wextra
LDLIBS = -lnuma

ifdef CXL
CXXFLAGS += -DUSE_CXL
endif

ifdef PLACEMENT
CXXFLAGS += -DPLACEMENT=$(PLACEMENT)
endif

bin/bench: bench.cpp prj.hpp ../common.hpp ../TPC-H/relation.hpp
	@mkdir -p bin
	$(CXX) $(CXXFLAGS) -o $@ $< $(LDLIBS)

clean:
	rm -rf bin

.PHONY: clean
