.DEFAULT_GOAL := all
.DELETE_ON_ERROR:
CROSS ?= arm-none-eabi-
CC := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy
SIZE := $(CROSS)size
HOST_CC ?= cc
PYTHON ?= python3
OPENOCD ?= openocd
BOARD_CFG ?= board/st_nucleo_f4.cfg
BUILD := build
KERNEL := third_party/freertos
PORT := $(KERNEL)/portable/GCC/ARM_CM4F
CPU := -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard
INCLUDES := -Iplatform -Ishared -Iapp -Iboot -Ithird_party/cmsis-core -Ithird_party/cmsis-device -I$(KERNEL)/include -I$(PORT)
CFLAGS := $(CPU) -std=gnu11 -Os -g3 -ffile-prefix-map=$(CURDIR)=. -ffunction-sections -fdata-sections -fno-common -fno-strict-aliasing -Wall -Wextra -Werror -MMD -MP
LDFLAGS := $(CPU) -nostartfiles -nostdlib -Wl,--gc-sections,--fatal-warnings,--build-id=none,-z,noexecstack
LIBS := -Wl,--start-group -lc -lgcc -Wl,--end-group
SHARED := $(wildcard shared/*.c) platform/fault.c
KERNEL_SRC := $(KERNEL)/list.c $(KERNEL)/tasks.c $(KERNEL)/queue.c $(PORT)/port.c
APP_SRC := $(wildcard app/*.c)
BOOT_SRC := $(wildcard boot/*.c)
objects = $(patsubst %.c,$(BUILD)/obj/%.o,$(1))
BASE := $(call objects,$(SHARED)) $(BUILD)/obj/platform/startup.o
APP := $(BASE) $(call objects,$(KERNEL_SRC) $(APP_SRC))
FAIL_APP := $(BASE) $(call objects,$(KERNEL_SRC)) $(patsubst app/%.c,$(BUILD)/fail/%.o,$(APP_SRC))
BOOT := $(BASE) $(call objects,$(BOOT_SRC))

.PHONY: all failing-b test check layout serial-check flash-boot clean
all: $(addprefix $(BUILD)/,boot.bin app_a.bin app_b.bin)
failing-b: $(BUILD)/trial_fail_b.bin

$(BUILD)/obj/%.o: %.c Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDES) -c $< -o $@

# Keep fault capture independent of FPU and lazy stacking.
$(BUILD)/obj/platform/fault.o: CFLAGS += -mgeneral-regs-only

$(BUILD)/fail/%.o: app/%.c Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDES) -DSENTINEL_TEST_FAIL_TRIAL=1 -c $< -o $@

$(BUILD)/obj/platform/startup.o: platform/startup.S Makefile
	@mkdir -p $(@D)
	$(CC) $(CPU) -g3 -ffile-prefix-map=$(CURDIR)=. -c $< -o $@

define link_image
$(BUILD)/$(1).elf: $(2) ld/$(3).ld ld/common.ld Makefile
	$$(CC) $$(LDFLAGS) -Tld/$(3).ld -Wl,-Map,$$(@:.elf=.map) $(2) $$(LIBS) -o $$@
	$$(SIZE) $$@
endef
$(eval $(call link_image,boot,$(BOOT),boot))
$(eval $(call link_image,app_a,$(APP),app_a))
$(eval $(call link_image,app_b,$(APP),app_b))
$(eval $(call link_image,trial_fail_b,$(FAIL_APP),app_b))

$(BUILD)/%.bin: $(BUILD)/%.elf Makefile
	$(OBJCOPY) -O binary $< $@

$(BUILD)/test_journal: shared/journal.c shared/journal.h tests/test_journal.c
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror -Ishared shared/journal.c tests/test_journal.c -o $@

$(BUILD)/test_app: tests/test_app.c app/health_policy.h app/dma_guard.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -O2 -Wall -Wextra -Werror -Iapp $< -o $@

test: $(BUILD)/test_journal $(BUILD)/test_app
	$(BUILD)/test_journal
	$(BUILD)/test_app
	HOSTCC="$(HOST_CC)" $(PYTHON) -m unittest discover -s tests -p 'test_*.py' -v

layout: all failing-b
	$(PYTHON) tools/check_layout.py --prefix $(CROSS) $(BUILD)

serial-check: layout
	HOSTCC="$(HOST_CC)" SENTINEL_BIN_DIR=$(BUILD) $(PYTHON) -m unittest discover -s tests -p 'test_upload.py' -k test_pyserial_cli_to_c_bootloader_parser -v

check: test serial-check

# Explicit manual action on the attached ST-LINK. Programs boot sectors only.
flash-boot: $(BUILD)/boot.elf
	$(OPENOCD) -f $(BOARD_CFG) -c "program $(BUILD)/boot.elf verify reset exit"

clean:
	$(RM) -r $(BUILD)

-include $(patsubst %.o,%.d,$(filter %.o,$(sort $(BOOT) $(APP) $(FAIL_APP))))
