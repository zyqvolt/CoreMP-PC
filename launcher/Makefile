.DEFAULT_GOAL := all

CXX = i686-w64-mingw32-g++
WINDRES = i686-w64-mingw32-windres
HOST_CXX ?= g++
PYTHON ?= python3
ZIP ?= zip
WEBVIEW109_SHA256 ?=
export CLIENT_MANIFEST_URL ?=
WEBVIEW_INCLUDE ?=
WEBVIEW2_INCLUDE ?= third-party/webview2

build := build
webview_sdk := third-party/webview2
webview_files := $(build)/WebView2Loader.dll $(build)/WebView2-LICENSE.txt
hook_files := ../hook/Makefile $(wildcard ../dl/*.cpp ../dl/*.h ../hook/*.cpp ../hook/*.h ../hook/*.py ../hook/*.rc ../hook/assets/*.* ../hook/assets/twemoji/72x72/*.png ../hook/assets/twemoji/72x72) sha256.h chat-settings.h http.h
hook_licenses := $(build)/Twemoji-Attribution.txt $(build)/Twemoji-LICENSE.txt
sources := ui.cpp browser.cpp webview-host.cpp runtime.cpp clients.cpp client-manifest.cpp query.cpp serverlist.cpp settings.cpp launch.cpp media.cpp
objects := $(sources:%.cpp=$(build)/%.o)
common_flags := -std=c++17 -Wall -Wextra -Wpedantic
CPPFLAGS += -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -DNOMINMAX -I$(build)
$(build)/browser.o $(build)/webview-host.o: CPPFLAGS += -isystem mingw -isystem $(WEBVIEW2_INCLUDE)
ifneq ($(strip $(WEBVIEW_INCLUDE)),)
$(build)/browser.o: CPPFLAGS += -DCOREMP_WITH_WEBVIEW -isystem $(WEBVIEW_INCLUDE)
LDLIBS += -lshlwapi -lversion -loleaut32
endif
CXXFLAGS ?= -Os
LDFLAGS += -static -mwindows -municode -s
LDLIBS += -lcomctl32 -lws2_32 -lwinhttp -lwintrust -lcrypt32 -ladvapi32 -lole32 -lshell32 -luuid -lgdi32 -lwindowscodecs -ldwmapi

.PHONY: all release test test-web clean FORCE
all: $(build)/coremp.exe $(webview_files) $(build)/coremp-hook.dll $(hook_licenses) $(build)/installer-welcome.bmp $(build)/installer-header.bmp | ../installer/build

release: $(build)/coremp.zip

$(build)/coremp.zip: $(build)/coremp.exe $(webview_files) $(build)/coremp-hook.dll $(hook_licenses)
	$(ZIP) -jXFS $@ $^

$(build)/coremp-hook.dll: $(hook_files) | $(build)
	$(MAKE) -C ../hook
	cp ../hook/build/coremp-hook.dll $@

$(build)/Twemoji-Attribution.txt: ../hook/assets/twemoji/README.txt | $(build)
	cp $< $@

$(build)/Twemoji-LICENSE.txt: ../hook/assets/twemoji/LICENSE-GRAPHICS.txt | $(build)
	cp $< $@

$(build)/WebView2Loader.dll: $(webview_sdk)/WebView2Loader.dll | $(build)
	cp $< $@

$(build)/WebView2-LICENSE.txt: $(webview_sdk)/LICENSE.txt | $(build)
	cp $< $@

$(build)/coremp.exe: $(objects) $(build)/resources.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(build)/%.o: %.cpp | $(build)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(common_flags) -MMD -MP -c $< -o $@

$(build)/ui.o: $(build)/version.h
$(build)/browser.o $(build)/webview-host.o: $(WEBVIEW2_INCLUDE)/WebView2.h mingw/EventToken.h
$(build)/runtime.o $(build)/settings.o: $(build)/runtime-config.h

$(build)/runtime-config.h: FORCE | $(build)
	$(PYTHON) web/runtime-config.py "$(WEBVIEW109_SHA256)" $@

$(build)/launch.o $(build)/clients.o $(build)/client-manifest.o: $(build)/support-files.h

$(build)/support-files.h: support-files.txt | $(build)
	{ echo 'constexpr const wchar_t* supportFiles[] = {'; sed 's/.*/    L"&",/' $<; echo '};'; } > $@

$(build)/logo.ico: resources/coremp.ico | $(build)
	cp $< $@

$(build)/installer-welcome.bmp $(build)/installer-header.bmp &: resources/installer-art.py resources/brand-dark.png resources/brand-light.png | $(build)
	$(PYTHON) resources/installer-art.py $(build)

$(build)/ui.html $(build)/version.h $(build)/version.nsh &: VERSION web/embed.py web/index.html web/app.css web/app.js resources/brand-dark.png resources/brand-light.png | $(build)
	$(PYTHON) web/embed.py $(build)

$(build)/resources.o: resources/sa-ol.rc resources/sa-ol.manifest $(build)/logo.ico $(build)/ui.html $(build)/version.h $(build)/version.nsh | $(build)
	$(WINDRES) -I resources -I $(build) -i $< -o $@

$(build) ../installer/build:
	mkdir -p $@

$(build)/tests: tests/core.cpp query.cpp serverlist.cpp launch.cpp client-manifest.cpp query.h serverlist.h launch.h settings.h json.h client-manifest.h $(build)/support-files.h | $(build)
	$(HOST_CXX) $(common_flags) -O2 -I. -I$(build) $(filter %.cpp,$^) -o $@

test: $(build)/tests
	./$(build)/tests

test-web:
	node tests/web.cjs

clean:
	$(MAKE) -C ../hook clean
	$(RM) -r $(build)

-include $(objects:.o=.d)
