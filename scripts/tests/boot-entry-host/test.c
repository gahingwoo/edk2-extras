// SPDX-License-Identifier: BSD-2-Clause-Patent
// BootEntryPlan.h: when is a boot entry left over from a system that is gone?
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../../ExtrasPkg/Library/BootEntryLib/BootEntryPlan.h"

static int checks, fails;
#define CHECK(c, what) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, what); } } while (0)

enum { NOWHERE, EMMC = 11, NVME = 22, OTHER_NVME = 33 };

static BEP_PARTITION part(int guid, unsigned number, bep_u64 disk)
{
    BEP_PARTITION p;
    memset(&p, 0, sizeof p);
    p.Signature[0] = (bep_u8)guid;
    p.Signature[15] = 0x55;
    p.SignatureType = 2;
    p.Number = number;
    p.Disk = disk;
    return p;
}

static void gone_tests(void)
{
    BEP_PARTITION here[4], old = part(1, 2, EMMC);

    here[0] = part(7, 1, EMMC);
    here[1] = part(8, 2, EMMC);
    CHECK(BepIsGone(&old, here, 2), "Windows written over Armbian on the eMMC: the old entry goes");

    here[1] = part(1, 2, EMMC);
    CHECK(!BepIsGone(&old, here, 2), "its partition is there");
    here[1] = part(1, 5, EMMC);
    CHECK(!BepIsGone(&old, here, 2), "there under another number");
    here[1] = part(1, 2, 0);
    CHECK(!BepIsGone(&old, here, 2), "a copy of it is on a USB drive");

    here[0] = part(7, 1, NVME);
    CHECK(!BepIsGone(&old, here, 1), "its disk is not here");
    CHECK(!BepIsGone(&old, here, 0), "no disk is here, or no partition table could be read");
    old = part(1, 2, OTHER_NVME);
    CHECK(!BepIsGone(&old, here, 1), "another NVMe drive is in the slot");
    old = part(1, 2, NOWHERE);
    here[0] = part(7, 1, 0);
    CHECK(!BepIsGone(&old, here, 1), "a USB drive or an entry of unknown origin always stays");
}

static void remember_tests(void)
{
    BEP_PARTITION list[BEP_MAX_REMEMBERED], p;
    bep_u32 count = 0, i;

    p = part(1, 1, 0);
    CHECK(!BepRemember(list, &count, &p) && count == 0, "not on a drive that can be taken out");
    p = part(1, 1, EMMC);
    CHECK(BepRemember(list, &count, &p) && count == 1, "on the eMMC");
    CHECK(!BepRemember(list, &count, &p) && count == 1, "no second time: no write");
    p.Disk = NVME;
    CHECK(BepRemember(list, &count, &p) && count == 1 && list[0].Disk == NVME, "moved to the NVMe drive");
    p.Disk = 0;
    CHECK(BepRemember(list, &count, &p) && count == 0, "moved to a USB drive: forgotten");
    for (i = 0; i < BEP_MAX_REMEMBERED + 3; i++) {
        p = part((int)i + 1, 1, EMMC);
        BepRemember(list, &count, &p);
    }
    CHECK(count == BEP_MAX_REMEMBERED && list[0].Signature[0] == 4, "a full list drops the oldest");
    p = part(4, 1, 0);
    CHECK(BepRemember(list, &count, &p) && count == BEP_MAX_REMEMBERED - 1 && list[0].Signature[0] == 5, "taken out of a full list");
}

static void path_tests(void)
{
    // VenHw(20 bytes), HD(2,GPT,13D00B12-...), File, End: the entry of 2026-12-24
    bep_u8 dp[20 + 42 + 8 + 4] = { 1, 4, 20, 0 }, *hd = dp + 20, *copy;
    BEP_PARTITION p;
    unsigned size, i, seed = 1;

    memcpy(hd, (bep_u8[]) { 4, 1, 42, 0, 2, 0, 0, 0 }, 8);
    for (i = 0; i < 16; i++)
        hd[24 + i] = (bep_u8)(0x10 + i);
    hd[40] = hd[41] = 2;
    memcpy(dp + 62, (bep_u8[]) { 4, 4, 8, 0, 'A', 0, 0, 0, 0x7F, 0xFF, 4, 0 }, 12);
    CHECK(BepFindHd(dp, sizeof dp) == 20, "after another node");
    CHECK(BepFindHd(hd, sizeof dp - 20) == 0, "short form");
    BepFromHd(hd, &p);
    CHECK(p.Number == 2 && p.SignatureType == 2 && p.Signature[0] == 0x10 && p.Signature[15] == 0x1F && p.Disk == 0, "fields");
    CHECK(BepFindHd(dp + 62, 12) == 12, "no partition");
    CHECK(BepFindHd((bep_u8[]) { 0x7F, 1, 4, 0, 4, 1, 42, 0 }, 8) == 8, "not past the end of an instance");

    for (size = 0; size < sizeof dp; size++) {          // cut anywhere: no byte after the end is read
        copy = malloc(size ? size : 1);
        memcpy(copy, dp, size);
        i = BepFindHd(copy, size);
        CHECK(i == (size >= 62 ? 20 : size), "a cut path");
        free(copy);
    }
    copy = malloc(sizeof dp);
    for (i = 0; i < 100000; i++) {
        unsigned n, at;
        memcpy(copy, dp, sizeof dp);
        for (n = 0; n < 3; n++) {
            seed = seed * 1103515245u + 12345u;
            copy[(seed >> 8) % sizeof dp] = (bep_u8)(seed >> 20);
        }
        at = BepFindHd(copy, sizeof dp);
        if (at < sizeof dp)
            BepFromHd(copy + at, &p);
    }
    free(copy);
}

static void disk_tests(void)
{
    bep_u8 a[16] = "SERIAL 1", k[64] = { 0 }, b[8] = { 0 };

    CHECK(BepDiskId(a, 16, 1) == BepDiskId(a, 16, 1), "the same disk");
    CHECK(BepDiskId(a, 16, 1) != BepDiskId(a, 16, 2), "another namespace or bus");
    CHECK(BepDiskId(a, 15, 1) != BepDiskId(a, 16, 1), "length counts");
    CHECK(!BepIsBlank(a, 16) && BepIsBlank(k, 64) && BepIsBlank((bep_u8 *)"        ", 8)
          && BepIsBlank((bep_u8[]) { 0xFF, 0xFF }, 2), "no serial number");

    CHECK(!BepIsLinuxFs(k, b), "zeros");
    k[56] = 0x53, k[57] = 0xEF;
    CHECK(BepIsLinuxFs(k, b), "ext4");
    k[56] = 0;
    CHECK(BepIsLinuxFs(k, (bep_u8 *)"_BHRfS_M"), "btrfs");
}

static void uboot_tests(void)
{
    enum { UNKNOWN, SD, EMMC_, NVME_, SATA, USB };
    static const struct { bep_u8 drive[3], sure[3]; unsigned count, first; const char *what; } S[] = {
        { { NVME_ }, { 1 }, 1, 0, "only the NVMe drive" },
        { { NVME_ }, { 0 }, 1, 0, "one that U-Boot may start is the one" },
        { { EMMC_, NVME_ }, { 1, 1 }, 2, 0, "eMMC before NVMe" },
        { { SD, NVME_ }, { 1, 1 }, 2, 0, "SD card before NVMe" },
        { { SD, USB }, { 1, 0 }, 2, 0, "one behind it does not matter" },
        { { NVME_, USB }, { 0, 1 }, 2, 2, "a btrfs before a sure one: cannot be told" },
        { { UNKNOWN }, { 1 }, 1, 1, "a drive of no known kind" },
        { { UNKNOWN, USB }, { 1, 1 }, 2, 2, "one of them of no known kind" },
        { { 0 }, { 0 }, 0, 0, "none" },
    };
    unsigned i;

    for (i = 0; i < sizeof S / sizeof *S; i++)
        CHECK(BepUBootStarts(S[i].drive, S[i].sure, S[i].count) == S[i].first, S[i].what);

    CHECK(BepUBootLooksAt(0, 0, 0), "a disk without partitions");
    CHECK(BepUBootLooksAt(0, 0, 1) && !BepUBootLooksAt(0, 0, 2), "none bootable: the first partition");
    CHECK(BepUBootLooksAt(1, 1, 4) && !BepUBootLooksAt(1, 0, 1), "one bootable: that one");

    /* TaishanPi 1M: boot.scr on partitions 1 to 4 of the eMMC, then U-Boot's order */
    CHECK(BepUBootFirst(3, 4, 1, 0, 1) == BEP_FIRST_YES, "boot.scr on a partition it looks at");
    CHECK(BepUBootFirst(2, 4, 0, 1, 1) == BEP_FIRST_YES, "an unread root with an Armbian label");
    CHECK(BepUBootFirst(2, 4, 0, 1, 0) == BEP_FIRST_MAYBE, "an unread Linux file system");
    CHECK(BepUBootFirst(2, 4, 0, 0, 1) == BEP_FIRST_NO, "extlinux.conf only: U-Boot's order decides");
    CHECK(BepUBootFirst(5, 4, 1, 0, 1) == BEP_FIRST_NO && BepUBootFirst(0, 4, 1, 0, 1) == BEP_FIRST_NO,
          "a partition it does not look at");

    CHECK(BepIsArmbianLabel((bep_u8 *)"armbi_root\0\0\0\0\0", 16, 1), "armbi_root");
    CHECK(BepIsArmbianLabel((bep_u8 *)"Armbian", 7, 1), "Armbian");
    CHECK(!BepIsArmbianLabel((bep_u8 *)"debian", 6, 1) && !BepIsArmbianLabel((bep_u8 *)"arm", 3, 1), "another one");
    CHECK(BepIsArmbianLabel((bep_u8 *)"A\0r\0m\0b\0i\0", 10, 2), "a GPT name");
    CHECK(!BepIsArmbianLabel((bep_u8 *)"A\0r\1m\0b\0i\0", 10, 2), "not ASCII");
}

int main(void)
{
    uboot_tests();
    gone_tests();
    remember_tests();
    path_tests();
    disk_tests();
    printf("%d of %d checks failed\n", fails, checks);
    return fails != 0;
}
