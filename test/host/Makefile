CC ?= cc
CFLAGS ?= -Wall -Wextra -Werror -std=c11
ROOT := ../..
SRCS := \
	$(ROOT)/src/setup_portal_util.c \
	$(ROOT)/src/setup_portal_boot_logic.c \
	$(ROOT)/src/setup_portal_timeout.c \
	test_portal_logic.c

.PHONY: test clean

test: test_portal_logic
	./test_portal_logic

test_portal_logic: $(SRCS)
	$(CC) $(CFLAGS) -I$(ROOT)/include -o $@ $(SRCS)

clean:
	rm -f test_portal_logic
