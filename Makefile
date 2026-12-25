TARGET   = hypr-xdg-session.so
PROTOCOL = xdg-session-management-v1
XML      = $(shell pkg-config --variable=pkgdatadir wayland-protocols)/staging/xdg-session-management/$(PROTOCOL).xml
DEPS     = hyprland pixman-1 libdrm libinput libudev wayland-server xkbcommon glib-2.0

CXXFLAGS ?= -O2
CXXFLAGS += -shared -fPIC -std=c++2b -Wall -Wno-narrowing
# nodelete keeps the library in memory after unloading, for clients that still use its objects.
LDFLAGS  += -Wl,-z,nodelete

SRC = src/main.cpp src/SessionManagement.cpp src/Store.cpp build/$(PROTOCOL).cpp

all: $(TARGET)

$(TARGET): $(SRC) $(wildcard src/*.hpp)
	$(CXX) $(CXXFLAGS) -Ibuild $(patsubst -I%,-isystem %,$(shell pkg-config --cflags $(DEPS))) $(SRC) -o $@ $(LDFLAGS) $(shell pkg-config --libs glib-2.0)

build/$(PROTOCOL).cpp: $(XML)
	mkdir -p build
	hyprwayland-scanner $< build

SHELL_XML = $(shell pkg-config --variable=pkgdatadir wayland-protocols)/stable/xdg-shell/xdg-shell.xml

build/client: tests/client.c build/$(PROTOCOL).cpp
	for kind in client-header private-code; do \
		ext=$$([ $$kind = client-header ] && echo -client.h || echo -client.c); \
		wayland-scanner $$kind $(XML) build/$(PROTOCOL)$$ext; \
		wayland-scanner $$kind $(SHELL_XML) build/xdg-shell$$ext; \
	done
	$(CC) -O1 -Wall -Ibuild tests/client.c build/*-client.c -o $@ $(shell pkg-config --cflags --libs wayland-client)

# Opens nested Hyprland windows, see tests/README.md.
check: $(TARGET) build/client
	python3 tests/run.py $(TESTS)

clean:
	rm -rf build $(TARGET)

.PHONY: all check clean
