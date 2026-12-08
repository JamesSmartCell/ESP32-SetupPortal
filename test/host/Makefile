CC ?= cc
CFLAGS ?= -Wall -Wextra -Werror -std=c11
ROOT := ../..
SRCS := \
	$(ROOT)/src/setup_portal_util.c \
	$(ROOT)/src/setup_portal_boot_logic.c \
	$(ROOT)/src/setup_portal_timeout.c \
	test_portal_logic.c
WS_SRCS := $(ROOT)/src/setup_portal_wifistore.c test_wifistore.c
OPT_SRCS := $(ROOT)/src/setup_portal_options.c $(ROOT)/src/setup_portal_wifistore.c test_options.c

.PHONY: test clean

test: test_portal_logic test_wifistore test_options
	./test_portal_logic
	./test_wifistore
	./test_options

test_portal_logic: $(SRCS)
	$(CC) $(CFLAGS) -I$(ROOT)/include -o $@ $(SRCS)

test_wifistore: $(WS_SRCS)
	$(CC) $(CFLAGS) -DSETUP_PORTAL_ENABLE_MULTI_NETWORK=1 -I$(ROOT)/include -o $@ $(WS_SRCS)

test_options: $(OPT_SRCS)
	$(CC) $(CFLAGS) -DSETUP_PORTAL_ENABLE_MULTI_NETWORK=1 -I$(ROOT)/include -o $@ $(OPT_SRCS)

clean:
	rm -f test_portal_logic test_wifistore test_options
