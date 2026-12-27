# Host tests for the SeedKeeper applet layer.  No card needed.
CC ?= cc
GOLDFISH_NEXUS_TMP ?= /tmp/goldfish-nexus
GOLDFISH_NEXUS_DEPS ?= $(GOLDFISH_NEXUS_TMP)/artifacts/deps
GOLDFISH_NEXUS_TESTS ?= $(GOLDFISH_NEXUS_TMP)/artifacts/tests
TEST_OUT ?= $(GOLDFISH_NEXUS_TESTS)/seedkeeper
LIBWALLY_ROOT ?= $(GOLDFISH_NEXUS_DEPS)/libwally-core
ROOT ?= $(abspath ../../..)
CRYPTO_DIR = $(ROOT)/components/crypto
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2 -DSEEDKEEPER_SECURE_CHANNEL=0 \
    -ffunction-sections -fdata-sections -I.. -I$(CRYPTO_DIR) \
    -I$(LIBWALLY_ROOT)/include
LDFLAGS ?= -Wl,--gc-sections
COMMON = ../seedkeeper.c $(CRYPTO_DIR)/crypto_utils.c \
    $(CRYPTO_DIR)/sha1.c
HDR = ../seedkeeper.h ../seedkeeper_transport.h $(CRYPTO_DIR)/crypto_utils.h

TARGETS = $(TEST_OUT)/test_seedkeeper $(TEST_OUT)/test_seedkeeper_flow

all: $(TARGETS)

$(TEST_OUT)/test_seedkeeper: test_seedkeeper.c $(COMMON) $(HDR)
	@mkdir -p $(TEST_OUT)
	$(CC) $(CFLAGS) -o $@ test_seedkeeper.c $(COMMON) $(LDFLAGS)

$(TEST_OUT)/test_seedkeeper_flow: test_seedkeeper_flow.c $(COMMON) $(HDR)
	@mkdir -p $(TEST_OUT)
	$(CC) $(CFLAGS) -o $@ test_seedkeeper_flow.c $(COMMON) $(LDFLAGS)

test: $(TARGETS)
	$(TEST_OUT)/test_seedkeeper
	$(TEST_OUT)/test_seedkeeper_flow

clean:
	rm -f test_seedkeeper test_seedkeeper_flow $(TARGETS)

.PHONY: all test clean
