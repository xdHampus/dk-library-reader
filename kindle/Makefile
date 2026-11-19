# Desktop preview build. Run inside `nix develop` from the repo root.
# Builds libbiblo first (into ../build/lib) and links against it.
CXX ?= g++
PKGS = gtk+-2.0 libcurl
LIBDIR = ../build/lib
CXXFLAGS += -std=c++17 -O2 -Wall -Wno-deprecated-declarations $(shell pkg-config --cflags $(PKGS)) -I../lib/include
LDLIBS += $(shell pkg-config --libs $(PKGS)) -L$(LIBDIR) -lbiblo -Wl,-rpath,$(abspath $(LIBDIR)) -lpthread

APP_SOURCES = src/main.cpp src/core.cpp src/i18n.cpp src/reader_view.cpp
APP_HEADERS = src/core.h src/i18n.h src/reader_view.h src/reader_protocol.h
READER_ASSETS = reader/index.html reader/reader.css reader/reader.js

all: build/biblo build/biblo-reader

build/biblo: $(APP_SOURCES) $(APP_HEADERS) $(LIBDIR)/libbiblo.so
	mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $(APP_SOURCES) $(LDLIBS)

build/biblo-reader: src/reader_webkit.cpp src/reader_protocol.h build/reader/.assets
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-deprecated-declarations \
		$$(pkg-config --cflags webkit2gtk-4.1) -o $@ src/reader_webkit.cpp \
		$$(pkg-config --libs webkit2gtk-4.1)

build/reader/.assets: $(READER_ASSETS) $(BIBLO_EPUBJS_TARBALL)
	test -n "$(BIBLO_EPUBJS_TARBALL)" || { echo "Run make inside nix develop"; exit 1; }
	mkdir -p build/reader
	cp $(READER_ASSETS) build/reader/
	tar -xOf "$(BIBLO_EPUBJS_TARBALL)" package/dist/epub.min.js > build/reader/epub.min.js
	tar -xOf "$(BIBLO_EPUBJS_TARBALL)" package/license > build/reader/epub.js-LICENSE
	touch $@

$(LIBDIR)/libbiblo.so: $(wildcard ../lib/src/*) ../lib/include/biblo/biblo.h ../lib/CMakeLists.txt
	cmake -S ../lib -B $(LIBDIR) -DBIBLO_TESTS=ON >/dev/null
	cmake --build $(LIBDIR) -j8 --target biblo

clean:
	rm -rf build
.PHONY: all clean
