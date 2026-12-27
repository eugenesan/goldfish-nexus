# Host tests for Nexus 5 GPT validation / fail-closed measurement.
CC ?= cc
GOLDFISH_NEXUS_TMP ?= /tmp/goldfish-nexus
GOLDFISH_NEXUS_DEPS ?= $(GOLDFISH_NEXUS_TMP)/artifacts/deps
GOLDFISH_NEXUS_TESTS ?= $(GOLDFISH_NEXUS_TMP)/artifacts/tests
TEST_OUT ?= $(GOLDFISH_NEXUS_TESTS)/nexus5
LIBWALLY_ROOT ?= $(GOLDFISH_NEXUS_DEPS)/libwally-core
ROOT ?= $(abspath ../../..)
CRYPTO_DIR = $(ROOT)/components/crypto
CFLAGS ?= -std=gnu11 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -O2 -ffunction-sections -fdata-sections -I.. -I$(CRYPTO_DIR) -I$(LIBWALLY_ROOT)/include
LDFLAGS ?= -Wl,--gc-sections
TARGET = $(TEST_OUT)/test_device_verify
SHA_TARGET = $(TEST_OUT)/test_sha256
CRYPTO_UTILS = $(CRYPTO_DIR)/crypto_utils.c $(CRYPTO_DIR)/sha1.c
SHA_CFLAGS = -std=gnu11 -Wall -Wextra -Werror -O2 -ffunction-sections -fdata-sections -I../../../goldfish/firmware/src/app -I$(CRYPTO_DIR) -I$(LIBWALLY_ROOT)/include

all: $(TARGET) $(SHA_TARGET)

$(TARGET): test_device_verify.c ../device_verify.c ../device_verify.h $(CRYPTO_UTILS) $(CRYPTO_DIR)/crypto_utils.h
	@mkdir -p $(TEST_OUT)
	$(CC) $(CFLAGS) -o $@ test_device_verify.c ../device_verify.c $(CRYPTO_UTILS) $(LDFLAGS)

$(SHA_TARGET): test_sha256.c $(CRYPTO_UTILS) $(CRYPTO_DIR)/crypto_utils.h
	@mkdir -p $(TEST_OUT)
	$(CC) $(SHA_CFLAGS) -o $@ test_sha256.c $(CRYPTO_UTILS) $(LDFLAGS)

test: $(TARGET) $(SHA_TARGET)
	$(TARGET) $(TEST_OUT)/disk.img
	$(SHA_TARGET)

clean:
	rm -f $(TARGET) $(SHA_TARGET) $(TEST_OUT)/disk.img

.PHONY: all test clean
