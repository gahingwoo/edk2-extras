# SPDX-License-Identifier: BSD-2-Clause-Patent
# Which boot entries are left over (BootEntryLib's BootEntryPlan.h), on the host. `make run`.
CFLAGS ?= -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
CFLAGS += -std=gnu11 -Wall -Wextra -Werror
HDR = ../../../ExtrasPkg/Library/BootEntryLib/BootEntryPlan.h

boot-entry-host: test.c $(HDR)
	$(CC) $(CFLAGS) -o $@ test.c

run: boot-entry-host
	./boot-entry-host

clean:
	rm -f boot-entry-host
