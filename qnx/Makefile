CC      := qcc
TARGET  := -Vgcc_ntoaarch64le
CFLAGS  := $(TARGET) -Wall -Wextra -O2 -Icommon
BUILD   := build

BINS := $(BUILD)/can_guard_resmgr \
        $(BUILD)/can_rx_drv \
        $(BUILD)/ha_supervisor \
        $(BUILD)/guard_cli

.PHONY: all clean

all: $(BUILD) $(BINS)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/can_guard_resmgr: can_guard_resmgr/main.c common/can_ipc.h
	$(CC) $(CFLAGS) -o $@ $<

$(BUILD)/can_rx_drv: can_rx_drv/main.c common/can_ipc.h
	$(CC) $(CFLAGS) -o $@ $<

$(BUILD)/ha_supervisor: ha_supervisor/main.c common/can_ipc.h
	$(CC) $(CFLAGS) -o $@ $<

$(BUILD)/guard_cli: guard_cli/main.c common/can_ipc.h
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -rf $(BUILD)
