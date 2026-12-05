CC       := qcc
TARGET   := -Vgcc_ntoaarch64le
CFLAGS   := $(TARGET) -Wall -Wextra -O2 -Icommon
HOST_CC  := cc
HOST_CFLAGS := -std=c99 -Wall -Wextra -Werror -O2 -Icommon
BUILD    := build

BINS := $(BUILD)/can_guard_resmgr \
        $(BUILD)/can_rx_drv \
        $(BUILD)/ha_supervisor \
        $(BUILD)/guard_cli

.PHONY: all clean test

all: $(BUILD) $(BINS)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/can_guard_resmgr: can_guard_resmgr/main.c common/guard_policy.c common/guard_policy.h common/can_ipc.h
	$(CC) $(CFLAGS) -o $@ can_guard_resmgr/main.c common/guard_policy.c

$(BUILD)/can_rx_drv: can_rx_drv/main.c common/can_ipc.h common/slcan_codec.h
	$(CC) $(CFLAGS) -o $@ can_rx_drv/main.c

$(BUILD)/ha_supervisor: ha_supervisor/main.c common/can_ipc.h
	$(CC) $(CFLAGS) -o $@ ha_supervisor/main.c

$(BUILD)/guard_cli: guard_cli/main.c common/can_ipc.h
	$(CC) $(CFLAGS) -o $@ guard_cli/main.c

test: $(BUILD)
	$(HOST_CC) $(HOST_CFLAGS) -o $(BUILD)/test_guard_policy ../tests/test_guard_policy.c common/guard_policy.c
	$(HOST_CC) $(HOST_CFLAGS) -o $(BUILD)/guard_cli_host guard_cli/main.c
	./$(BUILD)/test_guard_policy

clean:
	rm -rf $(BUILD)
