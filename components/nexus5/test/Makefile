# Host tests for Nexus 5 GPT validation / fail-closed measurement.
CC ?= cc
GOLDFISH_NEXUS_TMP ?= /tmp/goldfish-nexus
GOLDFISH_NEXUS_DEPS ?= $(GOLDFISH_NEXUS_TMP)/artifacts/deps
GOLDFISH_NEXUS_TESTS ?= $(GOLDFISH_NEXUS_TMP)/artifacts/tests
TEST_OUT ?= $(GOLDFISH_NEXUS_TESTS)/nexus5
MBEDTLS_HOST_ROOT ?= $(GOLDFISH_NEXUS_DEPS)/mbedtls-host
LIBWALLY_ROOT ?= $(GOLDFISH_NEXUS_DEPS)/libwally-core
CFLAGS ?= -std=gnu11 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -O2 -I.. -I$(MBEDTLS_HOST_ROOT)/include -I$(LIBWALLY_ROOT)/include
TARGET = $(TEST_OUT)/test_device_verify
SHA_TARGET = $(TEST_OUT)/test_sha256
CRYPTO_UTILS = ../../../goldfish/firmware/src/app/crypto_utils.c
SHA_CFLAGS = -std=gnu11 -Wall -Wextra -Werror -O2 -I../../../goldfish/firmware/src/app -I$(MBEDTLS_HOST_ROOT)/include

all: $(TARGET) $(SHA_TARGET)

$(TARGET): test_device_verify.c ../device_verify.c ../device_verify.h
	@mkdir -p $(TEST_OUT)
	$(CC) $(CFLAGS) -o $@ test_device_verify.c ../device_verify.c -L$(MBEDTLS_HOST_ROOT)/lib -lmbedcrypto

$(SHA_TARGET): test_sha256.c $(CRYPTO_UTILS) ../../../goldfish/firmware/src/app/crypto_utils.h
	@mkdir -p $(TEST_OUT)
	$(CC) $(SHA_CFLAGS) -o $@ test_sha256.c $(CRYPTO_UTILS) -L$(MBEDTLS_HOST_ROOT)/lib -lmbedcrypto

test: $(TARGET) $(SHA_TARGET)
	$(TARGET) $(TEST_OUT)/disk.img
	$(SHA_TARGET)

clean:
	rm -f $(TARGET) $(SHA_TARGET) $(TEST_OUT)/disk.img

.PHONY: all test clean
