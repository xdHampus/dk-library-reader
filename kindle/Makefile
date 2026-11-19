# Desktop preview build and tests. Run inside `nix develop` from the repo root.
# Builds libbiblo first (into ../build/lib) and links against it.
CXX ?= g++
APP_VERSION = 0.3.0
PKGS = gtk+-2.0 libcurl
LIBDIR = ../build/lib
CXXFLAGS += -std=c++17 -O2 -Wall -Wno-deprecated-declarations -I../lib/include -DAPP_VERSION='"$(APP_VERSION)"'
LIBBIBLO = -L$(LIBDIR) -lbiblo -Wl,-rpath,$(abspath $(LIBDIR))

APP_SRC = src/main.cpp src/async.cpp src/core.cpp src/downloads.cpp src/i18n.cpp src/text.cpp src/draw.cpp src/icons.cpp \
          src/covers.cpp src/rows.cpp src/screen_home.cpp src/screen_search.cpp src/screen_loans.cpp \
          src/screen_title.cpp src/screen_downloads.cpp src/screen_account.cpp src/screen_login.cpp src/preview.cpp
CORE_SRC = src/async.cpp src/core.cpp src/downloads.cpp src/i18n.cpp src/text.cpp
HEADERS = $(wildcard src/*.h)

# doctest from the flake's nixpkgs unless given (the Nix check passes it).
DOCTEST_INCLUDE ?= $(shell nix build --no-link --print-out-paths --inputs-from .. nixpkgs#doctest 2>/dev/null)/include

build/biblo: $(APP_SRC) $(HEADERS) $(LIBDIR)/libbiblo.so
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(shell pkg-config --cflags $(PKGS)) -o $@ $(APP_SRC) \
		$(shell pkg-config --libs $(PKGS)) $(LIBBIBLO) -lpthread

# Unit tests: no GTK, only GLib (the main loop for async) and libbiblo's
# offline fixtures.
build/tests: $(CORE_SRC) $(HEADERS) test/test_core.cpp test/test_i18n_keys.cpp $(LIBDIR)/libbiblo.so
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(shell pkg-config --cflags glib-2.0 libcurl) -isystem $(DOCTEST_INCLUDE) -Isrc \
		-DKINDLE_MOCK_DIR='"$(abspath ../lib/mock)"' -DKINDLE_SRC_DIR='"$(abspath src)"' \
		-o $@ test/test_core.cpp test/test_i18n_keys.cpp $(CORE_SRC) \
		$(shell pkg-config --libs glib-2.0 libcurl) $(LIBBIBLO) -lpthread

$(LIBDIR)/libbiblo.so: $(wildcard ../lib/src/*) ../lib/include/biblo/biblo.h ../lib/CMakeLists.txt
	cmake -S ../lib -B $(LIBDIR) -DBIBLO_TESTS=ON >/dev/null
	cmake --build $(LIBDIR) -j8 --target biblo

# Unit tests and the i18n key check.
test: build/tests
	./build/tests

# Every screen once, offline, under Xvfb.
smoke: build/biblo
	test/smoke.sh build/biblo

check: test smoke

clean:
	rm -rf build
.PHONY: clean test smoke check
