# MlxEth.dext: Ethernet over the BlueField-2's ConnectX-6 Dx host functions.
#
#   make check          plist checks and a syntax check against the DriverKit SDK
#   make dext           link the DEXT bundle, unsigned
#   make app SIGN_ID=…  signed activation app with the DEXT inside, and mlxethctl
#
# The identity comes from: security find-identity -v -p codesigning

# macOS ships GNU make 3.81, which does not pass exported variables to $(shell).
DEVELOPER_DIR ?= $(firstword $(wildcard /Applications/Xcode.app/Contents/Developer) $(shell xcode-select -p))
export DEVELOPER_DIR
DKSDK  := $(shell DEVELOPER_DIR=$(DEVELOPER_DIR) xcrun --sdk driverkit --show-sdk-path 2>/dev/null)
MACSDK := $(shell DEVELOPER_DIR=$(DEVELOPER_DIR) xcrun --sdk macosx --show-sdk-path 2>/dev/null)
IIG    := $(shell DEVELOPER_DIR=$(DEVELOPER_DIR) xcrun --find iig 2>/dev/null)
CC     := $(shell DEVELOPER_DIR=$(DEVELOPER_DIR) xcrun --find clang)
CXX    := $(shell DEVELOPER_DIR=$(DEVELOPER_DIR) xcrun --find clang++)
SIGN_ID ?=

B    := build
MELON := ../dext/Sources
ID   := com.melondma.ethernet.dext

INCS := -I Sources/melon -I Sources -I $(MELON)/core -I $(MELON)/hw -I $(MELON)/userclient -I $(B)/gen -I $(B)/gen/MlxEth
CXXFLAGS := -std=c++17 -arch arm64e -isysroot $(DKSDK) $(INCS) -O2 -g -Wall -Wextra -Werror \
    -Wno-unused-parameter -Wno-inconsistent-missing-override -Wno-missing-field-initializers \
    -Wno-unused-function -Wno-sign-compare -Wno-deprecated-declarations \
    -fno-rtti -fno-exceptions
IIGFLAGS := -x c++ -isysroot $(DKSDK) -D__IIG=1 -Wno-inconsistent-missing-override $(INCS)

CLASSES := MlxEthDriver MlxEthUserClient MlxEthInterface
GEN_H   := $(CLASSES:%=$(B)/gen/%.h)
SRCS    := $(CLASSES:%=Sources/%.cpp)
CORE    := MlxCmd MlxFwPages
HDRS    := $(wildcard Sources/*.h Sources/*.hpp Sources/melon/*.h $(MELON)/*/*.h $(MELON)/*/*.hpp)
OBJS    := $(SRCS:Sources/%.cpp=$(B)/%.o) $(B)/MlxEthHca.o $(B)/MlxEthRings.o $(CORE:%=$(B)/melon/%.o) $(CLASSES:%=$(B)/gen/%.iig.o)

.PHONY: all check check-layout dext app tool clean
.SECONDARY:

all: check dext

$(B)/gen/MlxEth:
	mkdir -p $@

$(B)/gen/%.h: Sources/%.iig | $(B)/gen/MlxEth
	$(IIG) --def $< --header $@ --impl $(B)/gen/$*.iig.cpp --framework-name MlxEth \
	    --deployment-target 22.0 -- $(IIGFLAGS)
	ln -sf ../$*.h $(B)/gen/MlxEth/$*.h

$(B)/%.o: Sources/%.cpp $(GEN_H) $(HDRS)
	$(CXX) $(CXXFLAGS) -c $< -o $@

# MelonDMA's own sources, compiled with its warning set.
$(B)/melon/%.o: $(MELON)/core/%.cpp $(HDRS) | $(B)/gen/MlxEth
	mkdir -p $(B)/melon
	$(CXX) $(CXXFLAGS) -Wno-error -c $< -o $@

$(B)/gen/%.iig.o: $(B)/gen/%.h
	$(CXX) $(CXXFLAGS) -c $(B)/gen/$*.iig.cpp -o $@

check: $(OBJS)
	plutil -lint MlxEth.dext/Info.plist MlxEth.dext/MlxEth.entitlements tools/mlxethctl.entitlements loader/*.plist
	@test "$$(plutil -extract IOKitPersonalities.MlxEthDriver.IOPCIMatch raw MlxEth.dext/Info.plist)" = "0xa2d615b3"
	@test "$$(/usr/libexec/PlistBuddy -c 'Print :com.apple.developer.driverkit.transport.pci:0:IOPCIMatch' MlxEth.dext/MlxEth.entitlements)" = "0xa2d615b3"

$(B)/MlxEth: $(OBJS)
	$(CXX) $(CXXFLAGS) -F $(DKSDK)/System/DriverKit/System/Library/Frameworks $(OBJS) \
	    -framework DriverKit -framework PCIDriverKit -framework NetworkingDriverKit -o $@

# Field offsets against a pinned Linux release. The headers are fetched, not kept.
LINUX_TAG := v6.12
LINUX_IFC := $(B)/linux/mlx5_ifc.h $(B)/linux/mlx5_ifc_fpga.h
$(LINUX_IFC):
	mkdir -p $(@D)
	curl -fsSL -o $@ https://raw.githubusercontent.com/torvalds/linux/$(LINUX_TAG)/include/linux/mlx5/$(@F)

check-layout: $(LINUX_IFC)
	$(CC) -isysroot $(MACSDK) -arch arm64 -std=gnu11 -Wall -Werror \
	    -Wno-gnu-variable-sized-type-not-at-end -fsyntax-only \
	    -I $(B)/linux -I Sources tests/check_layout.c
	@echo "layout matches Linux $(LINUX_TAG)"

dext: $(B)/MlxEth
	rm -rf $(B)/MlxEth.dext && mkdir -p $(B)/MlxEth.dext/Contents/MacOS
	cp $(B)/MlxEth $(B)/MlxEth.dext/Contents/MacOS/
	cp MlxEth.dext/Info.plist $(B)/MlxEth.dext/Contents/

tool: $(B)/mlxethctl

$(B)/mlxethctl: tools/mlxethctl.c Sources/MlxEthUCIO.h tools/mlxethctl.entitlements | $(B)/gen/MlxEth
	@test -n "$(SIGN_ID)" || { echo "SIGN_ID is required: an unsigned client cannot open the driver" >&2; exit 1; }
	$(CC) -isysroot $(MACSDK) -arch arm64 -std=c11 -Wall -Wextra -Werror -O2 -I Sources $< \
	    -framework IOKit -framework CoreFoundation -o $@
	@codesign --force --options runtime --timestamp=none --sign "$(SIGN_ID)" \
	    --entitlements tools/mlxethctl.entitlements $@

APP := $(B)/MelonEthernet.app
app: check dext tool
	@codesign --force --options runtime --timestamp=none --sign "$(SIGN_ID)" \
	    --entitlements MlxEth.dext/MlxEth.entitlements $(B)/MlxEth.dext
	rm -rf $(APP) && mkdir -p $(APP)/Contents/MacOS $(APP)/Contents/Library/SystemExtensions
	$(shell DEVELOPER_DIR=$(DEVELOPER_DIR) xcrun --find swiftc) -O -sdk $(MACSDK) -framework SystemExtensions \
	    ../dext/loader/mlx_activate.swift -o $(APP)/Contents/MacOS/mlx_activate
	cp loader/LoaderInfo.plist $(APP)/Contents/Info.plist
	cp -R $(B)/MlxEth.dext $(APP)/Contents/Library/SystemExtensions/$(ID).systemextension
	@codesign --force --options runtime --timestamp=none --sign "$(SIGN_ID)" \
	    --entitlements loader/Loader.entitlements $(APP)
	@echo "built $(APP); activate with: $(APP)/Contents/MacOS/mlx_activate --activate $(ID)"

clean:
	rm -rf $(B)
