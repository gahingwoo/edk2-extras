/** @file
 *
 *  Stands in for an OS loader on the test disks.  It prints, on the
 *  console,
 *
 *    TESTLOADER: <file it was started from>
 *    TESTLOADER: volume <what \qemutest.txt of its volume says>
 *    TESTLOADER: screen <width>x<height> format <pixel format>
 *    TESTLOADER: done
 *
 *  and returns.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Uefi.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>

STATIC
VOID
PrintVolume (
  IN EFI_HANDLE  Volume
  )
{
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  CHAR8                            Text[64];
  UINTN                            Size;

  if (EFI_ERROR (gBS->HandleProtocol (Volume, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
      EFI_ERROR (Fs->OpenVolume (Fs, &Root)))
  {
    return;
  }

  if (!EFI_ERROR (Root->Open (Root, &File, L"\\qemutest.txt", EFI_FILE_MODE_READ, 0))) {
    Size = sizeof (Text) - 1;
    if (!EFI_ERROR (File->Read (File, &Size, Text))) {
      Text[Size] = '\0';
      Print (L"TESTLOADER: volume %a\n", Text);
    }

    File->Close (File);
  }

  Root->Close (Root);
}

EFI_STATUS
EFIAPI
TestLoaderEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                    Status;
  EFI_LOADED_IMAGE_PROTOCOL     *Image;
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop;
  CHAR16                        *Path;

  Status = gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Image);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Path = ConvertDevicePathToText (Image->FilePath, FALSE, FALSE);
  Print (L"\nTESTLOADER: %s\n", (Path != NULL) ? Path : L"?");
  if (Path != NULL) {
    FreePool (Path);
  }

  PrintVolume (Image->DeviceHandle);

  if (!EFI_ERROR (gBS->HandleProtocol (gST->ConsoleOutHandle, &gEfiGraphicsOutputProtocolGuid, (VOID **)&Gop))) {
    Print (
      L"TESTLOADER: screen %ux%u format %u\n",
      Gop->Mode->Info->HorizontalResolution,
      Gop->Mode->Info->VerticalResolution,
      (UINT32)Gop->Mode->Info->PixelFormat
      );
  } else {
    Print (L"TESTLOADER: no screen\n");
  }

  Print (L"TESTLOADER: done\n");
  gBS->Stall (300 * 1000);
  return EFI_SUCCESS;
}
