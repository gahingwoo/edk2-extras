# SPDX-License-Identifier: BSD-2-Clause-Patent
# UsbDiskModeDxe's SCSI, bulk-only and control request code, and its DWC3
# driver over a model of the controller, and the rules for an installer, on
# the host. `make run`.
CFLAGS ?= -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
CFLAGS += -std=gnu11 -Wall -Wextra -Werror -DUSB_DISK_HOST_TEST -I. -I$(SRC)
SRC = ../../../ExtrasPkg/Drivers/UsbDiskModeDxe
CORE = $(SRC)/ScsiDisk.c $(SRC)/BulkOnly.c $(SRC)/UsbRequests.c
HDR = HostShim.h TestDisk.h $(SRC)/UsbDiskCore.h $(SRC)/Dwc3Device.h $(SRC)/LinkWatch.h

all: bulk-only-host dwc3-host auto-host

bulk-only-host: bulk-only.c $(CORE) $(HDR)
	$(CC) $(CFLAGS) -o $@ bulk-only.c $(CORE)

dwc3-host: dwc3.c $(CORE) $(SRC)/Dwc3Device.c $(HDR)
	$(CC) $(CFLAGS) -o $@ dwc3.c $(CORE) $(SRC)/Dwc3Device.c

auto-host: auto.c $(SRC)/AutoSession.c $(SRC)/AutoSession.h $(HDR)
	$(CC) $(CFLAGS) -o $@ auto.c $(SRC)/AutoSession.c

run: all
	./bulk-only-host
	./dwc3-host
	./auto-host

clean:
	rm -f bulk-only-host dwc3-host auto-host
