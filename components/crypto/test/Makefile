# Host KATs for the shared crypto facade.  Builds a small host libwally
# archive only for wally_aes (raw AES block) so the test exercises the same
# primitive used on the target and simulator.
CC ?= cc
AR ?= ar
GOLDFISH_NEXUS_TMP ?= /tmp/goldfish-nexus
GOLDFISH_NEXUS_DEPS ?= $(GOLDFISH_NEXUS_TMP)/artifacts/deps
GOLDFISH_NEXUS_TESTS ?= $(GOLDFISH_NEXUS_TMP)/artifacts/tests
TEST_OUT ?= $(GOLDFISH_NEXUS_TESTS)/crypto
LIBWALLY_ROOT ?= $(GOLDFISH_NEXUS_DEPS)/libwally-core
ROOT ?= $(abspath ../../..)
CRYPTO_DIR = $(ROOT)/components/crypto
WALLY_CONFIG = $(ROOT)/goldfish/firmware/lib/wally/config
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2 -I$(CRYPTO_DIR) \
    -I$(LIBWALLY_ROOT)/include
WALLY_CFLAGS = -O2 -DBUILD_MINIMAL -DWALLY_ABI_NO_ELEMENTS \
    -I$(WALLY_CONFIG) -I$(LIBWALLY_ROOT) -I$(LIBWALLY_ROOT)/include \
    -I$(LIBWALLY_ROOT)/src -I$(LIBWALLY_ROOT)/src/ccan \
    -I$(LIBWALLY_ROOT)/src/secp256k1/include
SRCS = test_crypto.c $(CRYPTO_DIR)/crypto_utils.c \
    $(CRYPTO_DIR)/sha1.c
TARGET = $(TEST_OUT)/test_crypto
WALLY_LIB = $(TEST_OUT)/libwally-host.a
WALLY_OBJ = $(TEST_OUT)/combined.o

all: $(TARGET)

$(TEST_OUT):
	mkdir -p $(TEST_OUT)

$(WALLY_OBJ): $(LIBWALLY_ROOT)/src/amalgamation/combined.c | $(TEST_OUT)
	$(CC) $(WALLY_CFLAGS) -c $< -o $@

$(WALLY_LIB): $(WALLY_OBJ)
	$(AR) rcs $@ $<

$(TARGET): $(SRCS) $(CRYPTO_DIR)/crypto_utils.h $(WALLY_LIB)
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(WALLY_LIB)

test: $(TARGET)
	$(TARGET)

clean:
	rm -f $(TARGET) $(WALLY_LIB) $(WALLY_OBJ)

.PHONY: all test clean
