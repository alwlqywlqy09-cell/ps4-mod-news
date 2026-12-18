CC := clang
LD := ld.lld
export OO_PS4_TOOLCHAIN GOLDHEN_SDK

BUILD := build
OUT_DIR := ../build/prx
TARGET := $(OUT_DIR)/nexora_probe.prx
OBJ := $(BUILD)/nexora_probe.o $(BUILD)/plugin_common.o
TOOLCHAIN_BIN := $(OO_PS4_TOOLCHAIN)/bin/linux
CFLAGS := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -D__FINAL__=1 \
          -isysroot $(OO_PS4_TOOLCHAIN) -isystem $(OO_PS4_TOOLCHAIN)/include \
          -I$(GOLDHEN_SDK)/include -Iinclude -c
LDFLAGS := -m elf_x86_64 -pie --script $(OO_PS4_TOOLCHAIN)/link.x -e _init --eh-frame-hdr \
           -L$(OO_PS4_TOOLCHAIN)/lib -L$(GOLDHEN_SDK) \
           -lSceLibcInternal -lGoldHEN_Hook -lkernel -lSceSysmodule

.PHONY: all clean
all: $(TARGET)

$(BUILD) $(OUT_DIR):
	mkdir -p $@

$(BUILD)/nexora_probe.o: src/nexora_probe.c include/plugin_common.h include/git_ver.h | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $<

$(BUILD)/plugin_common.o: src/plugin_common.c include/plugin_common.h | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $<

$(TARGET): $(OBJ) $(GOLDHEN_SDK)/build/crtprx.o $(GOLDHEN_SDK)/libGoldHEN_Hook.a | $(OUT_DIR)
	$(LD) $(GOLDHEN_SDK)/build/crtprx.o $(OBJ) -o $(BUILD)/nexora_probe.elf $(LDFLAGS)
	$(TOOLCHAIN_BIN)/create-fself -in=$(BUILD)/nexora_probe.elf -out=$(BUILD)/nexora_probe.oelf --lib=$(TARGET) --paid 0x3800000000000011

test-output: $(TARGET)
	test -s $(TARGET)
	file $(TARGET)

clean:
	rm -rf $(BUILD) $(TARGET)
