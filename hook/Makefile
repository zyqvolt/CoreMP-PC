CXX = i686-w64-mingw32-g++
WINDRES = i686-w64-mingw32-windres
PYTHON ?= python3
HOST_CXX ?= g++
CXXFLAGS ?= -Os
CPPFLAGS += -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0601 -DNOMINMAX

.PHONY: all clean test
all: build/coremp-hook.dll

sources := hook.cpp splash.cpp chat.cpp chat-render.cpp ../dl/dl.cpp ../dl/download.cpp ../dl/objectpool.cpp ../dl/models.cpp
headers := splash.h chat.h chat-render.h chat-content.h patch.h ../dl/dl.h ../dl/download.h ../dl/rpc.h ../launcher/sha256.h ../launcher/chat-settings.h ../launcher/http.h
emoji_files := $(wildcard assets/twemoji/72x72/*.png) $(wildcard assets/twemoji/72x72)

build/coremp-hook.dll: $(sources) $(headers) build/emoji-names.h build/assets.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -Ibuild -std=c++17 -Wall -Wextra -Wpedantic -ffunction-sections -fdata-sections -shared -static -s -Wl,--kill-at,--gc-sections -o $@ $(sources) build/assets.o -ladvapi32 -lole32 -luuid -lwindowscodecs -lgdi32 -lshell32 -lwinhttp

build/assets.o: assets.rc assets/splash.png build/layers.png build/emoji.png
	$(WINDRES) -i $< -o $@

build/layers.png: assets/splash.png layers.py | build
	$(PYTHON) layers.py $< $@

build/emoji.png build/emoji-names.h &: assets/emoji.txt emoji.py $(emoji_files) | build
	$(PYTHON) emoji.py $< assets/twemoji/72x72 build/emoji.png build/emoji-names.h

test: build/test-chat build/test-dl
	./build/test-chat
	./build/test-dl

build/test-dl: ../dl/tests/rpc.cpp ../dl/rpc.h | build
	$(HOST_CXX) -std=c++17 -Wall -Wextra -Wpedantic -o $@ $<

build/test-chat: tests/chat.cpp chat-content.h build/emoji-names.h ../launcher/chat-settings.h
	$(HOST_CXX) -Ibuild -std=c++17 -Wall -Wextra -Wpedantic -o $@ $<

build:
	mkdir -p $@

clean:
	$(RM) -r build
