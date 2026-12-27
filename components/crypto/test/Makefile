# Host KATs for the shared crypto facade.  Links only libwally's src/aes.c
# (wally_aes, raw AES block) so the test exercises the same primitive used on
# the target and simulator without rebuilding the full amalgamation.
CC ?= cc
GOLDFISH_NEXUS_TMP ?= /tmp/goldfish-nexus
GOLDFISH_NEXUS_DEPS ?= $(GOLDFISH_NEXUS_TMP)/artifacts/deps
GOLDFISH_NEXUS_TESTS ?= $(GOLDFISH_NEXUS_TMP)/artifacts/tests
TEST_OUT ?= $(GOLDFISH_NEXUS_TESTS)/crypto
LIBWALLY_ROOT ?= $(GOLDFISH_NEXUS_DEPS)/libwally-core
ROOT ?= $(abspath ../../..)
CRYPTO_DIR = $(ROOT)/components/crypto
WALLY_CONFIG = $(ROOT)/goldfish/firmware/lib/wally/config
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2 -ffunction-sections -fdata-sections \
    -I$(CRYPTO_DIR) -I$(LIBWALLY_ROOT)/include
LDFLAGS ?= -Wl,--gc-sections
WALLY_CFLAGS = -O2 -DBUILD_MINIMAL -DWALLY_ABI_NO_ELEMENTS \
    -ffunction-sections -fdata-sections \
    -I$(WALLY_CONFIG) -I$(LIBWALLY_ROOT) -I$(LIBWALLY_ROOT)/include \
    -I$(LIBWALLY_ROOT)/src -I$(LIBWALLY_ROOT)/src/ccan \
    -I$(LIBWALLY_ROOT)/src/secp256k1/include
SRCS = test_crypto.c $(CRYPTO_DIR)/crypto_utils.c \
    $(CRYPTO_DIR)/sha1.c wally_clear_stub.c
TARGET = $(TEST_OUT)/test_crypto
WALLY_OBJ = $(TEST_OUT)/wally_aes.o

all: $(TARGET)

$(TEST_OUT):
	mkdir -p $(TEST_OUT)

$(WALLY_OBJ): $(LIBWALLY_ROOT)/src/aes.c | $(TEST_OUT)
	$(CC) $(WALLY_CFLAGS) -c $< -o $@

$(TARGET): $(SRCS) $(CRYPTO_DIR)/crypto_utils.h $(WALLY_OBJ)
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(WALLY_OBJ) $(LDFLAGS)

test: $(TARGET)
	$(TARGET)

clean:
	rm -f $(TARGET) $(WALLY_OBJ)

.PHONY: all test clean
