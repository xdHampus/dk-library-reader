# Desktop preview build. Run inside `nix develop` from the repo root.
# Builds libbiblo first (into ../build/lib) and links against it.
CXX ?= g++
APP_VERSION = 0.3.0
PKGS = gtk+-2.0 libcurl
LIBDIR = ../build/lib
CXXFLAGS += -std=c++17 -O2 -Wall -Wno-deprecated-declarations $(shell pkg-config --cflags $(PKGS)) -I../lib/include -DAPP_VERSION='"$(APP_VERSION)"'
LDLIBS += $(shell pkg-config --libs $(PKGS)) -L$(LIBDIR) -lbiblo -Wl,-rpath,$(abspath $(LIBDIR)) -lpthread

build/biblo: src/main.cpp src/async.cpp src/async.h src/core.cpp src/core.h src/i18n.cpp src/i18n.h $(LIBDIR)/libbiblo.so
	mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ src/main.cpp src/async.cpp src/core.cpp src/i18n.cpp $(LDLIBS)

$(LIBDIR)/libbiblo.so: $(wildcard ../lib/src/*) ../lib/include/biblo/biblo.h ../lib/CMakeLists.txt
	cmake -S ../lib -B $(LIBDIR) -DBIBLO_TESTS=ON >/dev/null
	cmake --build $(LIBDIR) -j8 --target biblo

clean:
	rm -rf build
.PHONY: clean
