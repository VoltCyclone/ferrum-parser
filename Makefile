HOST_CC ?= cc
BUILD   ?= build
WARN    := -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion
SAN     := -fsanitize=address,undefined -fno-sanitize-recover=all

.PHONY: test check-arm clean

test: $(BUILD)/ferrum_parse_test $(BUILD)/ferrum_parse_test_big
	$(BUILD)/ferrum_parse_test
	$(BUILD)/ferrum_parse_test_big

$(BUILD)/ferrum_parse_test: ferrum_parse.c ferrum_parse.h test/ferrum_parse_test.c
	@mkdir -p $(BUILD)
	$(HOST_CC) -std=c11 -O1 -g $(WARN) -Werror $(SAN) -I. ferrum_parse.c test/ferrum_parse_test.c -o $@

# Same tests with the line size a Mouse Proxy consumer needs.
$(BUILD)/ferrum_parse_test_big: ferrum_parse.c ferrum_parse.h test/ferrum_parse_test.c
	@mkdir -p $(BUILD)
	$(HOST_CC) -std=c11 -O1 -g $(WARN) -Werror $(SAN) -DFERRUM_LINE_MAX=8192 -I. ferrum_parse.c test/ferrum_parse_test.c -o $@

# Cross-compile check for Cortex-M / RISC-V consumers (size report only).
ARM_CC ?= arm-none-eabi-gcc
check-arm:
	@mkdir -p $(BUILD)
	$(ARM_CC) -std=c11 -Os -mcpu=cortex-m7 -mthumb $(WARN) -Werror -ffunction-sections -c ferrum_parse.c -o $(BUILD)/ferrum_parse.arm.o
	arm-none-eabi-size $(BUILD)/ferrum_parse.arm.o

clean:
	rm -rf $(BUILD)
