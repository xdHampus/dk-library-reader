# Desktop preview build. Run inside `nix develop` (sets EREOLEN_WRAPPER).
CXX ?= g++
PKGS = gtk+-2.0 libcurl
CXXFLAGS += -std=c++17 -O2 -Wall -Wno-deprecated-declarations $(shell pkg-config --cflags $(PKGS)) -I$(EREOLEN_WRAPPER)/include
LDLIBS += $(shell pkg-config --libs $(PKGS)) -L$(EREOLEN_WRAPPER)/lib -lereolenwrapper -Wl,-rpath,$(EREOLEN_WRAPPER)/lib -lpthread

build/ereolen: src/main.cpp src/core.cpp src/core.h
	mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ src/main.cpp src/core.cpp $(LDLIBS)

clean:
	rm -rf build
.PHONY: clean
