# SPDX-License-Identifier: BSD-2-Clause-Patent
# What the list of systems looks like (SystemListLib ListScreen.h), on the host. `make run`.
CFLAGS ?= -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
CFLAGS += -std=gnu11 -Wall -Wextra -Werror
HDR = ../../../ExtrasPkg/Library/SystemListLib/ListScreen.h

system-list-host: test.c $(HDR)
	$(CC) $(CFLAGS) -o $@ test.c

run: system-list-host
	./system-list-host

clean:
	rm -f system-list-host
