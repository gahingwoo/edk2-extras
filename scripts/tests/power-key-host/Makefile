# SPDX-License-Identifier: BSD-2-Clause-Patent
# When a press of the power key counts (PowerKeyDxe), on the host. `make run`.
CFLAGS ?= -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
CFLAGS += -std=gnu11 -Wall -Wextra -Werror -I$(SRC)
SRC = ../../../ExtrasPkg/Drivers/PowerKeyDxe

run: power-key-host
	./power-key-host

power-key-host: test.c $(SRC)/HoldPlan.h $(SRC)/Rk806Key.h
	$(CC) $(CFLAGS) -o $@ test.c

clean:
	rm -f power-key-host
