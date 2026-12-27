SDK := /Library/Developer/CommandLineTools/SDKs/MacOSX13.3.sdk
KFW := $(SDK)/System/Library/Frameworks/Kernel.framework
KEXT := build/IntelISH.kext
BIN := $(KEXT)/Contents/MacOS/IntelISH

CXXFLAGS := -arch x86_64 -mmacosx-version-min=12.0 -mkernel -fapple-kext \
            -std=gnu++17 -O2 -Wall -Wextra -Wno-deprecated-declarations -Wno-inconsistent-missing-override -nostdinc \
            -fno-builtin -fno-exceptions -fno-rtti -fno-common -fno-threadsafe-statics \
            -DKERNEL -DKERNEL_PRIVATE -DDRIVER_PRIVATE -DAPPLE -DNeXT \
            -isysroot $(SDK) \
            -I$(KFW)/Headers \
            -I$(KFW)/PrivateHeaders

LDFLAGS := -arch x86_64 -mmacosx-version-min=12.0 -isysroot $(SDK) \
           -Xlinker -kext -nostdlib -lkmodc++ -lkmod -lcc_kext

all: $(BIN)

build/IntelISH_info.c:
	@mkdir -p build
	@printf '%s\n' \
	'#include <mach/mach_types.h>' \
	'extern kern_return_t _start(kmod_info_t *ki, void *data);' \
	'extern kern_return_t _stop(kmod_info_t *ki, void *data);' \
	'__attribute__((visibility("default"))) KMOD_EXPLICIT_DECL(com.fujitsu.driver.IntelISH, "1.0.0", _start, _stop)' \
	'__private_extern__ kmod_start_func_t *_realmain = 0;' \
	'__private_extern__ kmod_stop_func_t *_antimain = 0;' \
	'__private_extern__ int _kext_apple_cc = __APPLE_CC__;' > $@

build/IntelISH_info.o: build/IntelISH_info.c
	clang -arch x86_64 -mmacosx-version-min=12.0 -mkernel -O2 -nostdinc -DKERNEL -DAPPLE -DNeXT \
	      -isysroot $(SDK) -I$(KFW)/Headers -c $< -o $@

build/IntelISH.o: IntelISH.cpp IntelISH.hpp
	@mkdir -p build
	clang++ $(CXXFLAGS) -c IntelISH.cpp -o $@

$(BIN): build/IntelISH.o build/IntelISH_info.o Info.plist
	@mkdir -p $(KEXT)/Contents/MacOS
	clang++ $(LDFLAGS) build/IntelISH.o build/IntelISH_info.o -o $(BIN)
	cp Info.plist $(KEXT)/Contents/Info.plist
	@echo "Built $(KEXT) successfully!"

clean:
	rm -rf build
