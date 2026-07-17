APP_NAME := BB10RDP
QNX_HOST ?= C:/bbndk_api/host_10_3_1_12/win32/x86
QNX_TARGET ?= C:/bbndk_api/target_10_3_1_995/qnx6
PLATFORM_VERSION ?= 10.3.1.995
OUTPUT_DIR ?= ../../../outputs
QNX_HOST_FWD := $(subst \,/,$(QNX_HOST))
QNX_TARGET_FWD := $(subst \,/,$(QNX_TARGET))

QMAKE := $(QNX_HOST_FWD)/usr/bin/qmake.exe
PACKAGER := $(QNX_HOST_FWD)/usr/bin/blackberry-nativepackager.bat
QMAKE_SPEC := $(QNX_TARGET_FWD)/usr/share/qt4/mkspecs/blackberry-armv7le-qcc

.PHONY: all first qmake-arm debug release clean package-debug package-release

all: debug
first: debug

qmake-arm:
	mkdir -p arm
	cd arm && $(QMAKE) -spec $(QMAKE_SPEC) CONFIG+=debug_and_release CONFIG+=device ../BB10RDP.pro

debug: qmake-arm
	$(MAKE) -C arm -f Makefile.Debug

release: qmake-arm
	$(MAKE) -C arm -f Makefile.Release

clean:
	-$(MAKE) -C arm -f Makefile.Debug clean
	-$(MAKE) -C arm -f Makefile.Release clean

package-debug: debug
	mkdir -p $(OUTPUT_DIR)
	$(PACKAGER) -devMode -package $(OUTPUT_DIR)/$(APP_NAME)-device-debug-devmode.bar bar-descriptor.xml -platformVersion $(PLATFORM_VERSION) -configuration Device-Debug

# -devMode: BlackBerry signing servers are gone, so an unsigned release BAR can
# no longer be produced/installed; devMode packaging keeps it sideloadable.
package-release: release
	mkdir -p $(OUTPUT_DIR)
	$(PACKAGER) -devMode -package $(OUTPUT_DIR)/$(APP_NAME)-device-release.bar bar-descriptor.xml -platformVersion $(PLATFORM_VERSION) -configuration Device-Release
