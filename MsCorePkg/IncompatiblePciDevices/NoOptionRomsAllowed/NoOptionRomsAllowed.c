/**@file
NoOptionRomsAllowed.c

Implements the IncompatiblePciDevices protocol to disable loading *ALL* PCI option ROMS
from the device ROM BAR.  This still allows the PciPlatformProtocol to provide an
option ROM from the UEFI Image.

Copyright (C) Microsoft Corporation. All rights reserved.
SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>

#include <IndustryStandard/Acpi10.h>
#include <IndustryStandard/Pci22.h>

#include <Protocol/IncompatiblePciDeviceSupport.h>

#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiApplicationEntryPoint.h>
#include <Library/UefiBootServicesTableLib.h>

EFI_STATUS
EFIAPI
NoRomsCheckDevice (
  IN  EFI_INCOMPATIBLE_PCI_DEVICE_SUPPORT_PROTOCOL  *This,
  IN  UINTN                                         VendorId,
  IN  UINTN                                         DeviceId,
  IN  UINTN                                         RevisionId,
  IN  UINTN                                         SubsystemVendorId,
  IN  UINTN                                         SubsystemDeviceId,
  OUT VOID                                          **Configuration
  );

static EFI_INCOMPATIBLE_PCI_DEVICE_SUPPORT_PROTOCOL  mNoRomsProtocol = { NoRomsCheckDevice };

typedef struct {
  EFI_ACPI_QWORD_ADDRESS_SPACE_DESCRIPTOR    AddrDescriptor;
  EFI_ACPI_END_TAG_DESCRIPTOR                AddrEnd;
} NO_ROMS_CONFIGURATION;

//
//  This configuration uses a QWORD Address Space Descriptor because the
//  Incompatible PCI Device Support Protocol describes special PCI resource
//  requirements with ACPI resource descriptors. It is set up to make PciBusDxe
//  ignore the device's option ROM BAR while still allowing PciPlatformProtocol
//  to provide an option ROM image. Per the PI-defined encoding,
//  AddrTranslationOffset == PCI_MAX_BAR identifies the option ROM BAR.
//
//  SpecificFlag is a UINT8 type-specific flag, not an enum. When
//  AddrTranslationOffset == PCI_MAX_BAR, SpecificFlag == 0 tells PciBusDxe to
//  skip probing the option ROM BAR; other SpecificFlag values are ignored.
//
static NO_ROMS_CONFIGURATION  mNoRomsConfiguration = {
  // EFI_ACPI_QWORD_ADDRESS_SPACE_DESCRIPTOR
  {
    //   ACPI_LARGE_RESOURCE_HEADER
    {
      { ACPI_QWORD_ADDRESS_SPACE_DESCRIPTOR },
      sizeof (EFI_ACPI_QWORD_ADDRESS_SPACE_DESCRIPTOR) - sizeof (ACPI_LARGE_RESOURCE_HEADER)
    },
    //   rest of EFI_ACPI_QWORD_ADDRESS_SPACE_DESCRIPTOR
    ACPI_ADDRESS_SPACE_TYPE_MEM,                  // ResType
    0,                                            // GenFlag
    0,                                            // SpecificFlag
    0,                                            // AddrSpaceGranularity
    0,                                            // AddrRangeMin
    0,                                            // AddrRangeMax
    PCI_MAX_BAR,                                  // AddrTranslationOffset (option ROM BAR)
    0                                             // AddrLen
  },
  // ACPI_END_TAG
  { ACPI_END_TAG_DESCRIPTOR, 0          }
};

/**
 * Incompatible Pci Device Support Protocol CheckDevice
 *
 * This function forces the PciBusDxe driver to ignore all
 * PCI devices Option Rom BAR.
 *
 *
 * @param This
 * @param VendorId
 * @param DeviceId
 * @param RevisionId
 * @param SubsystemVendorId
 * @param SubsystemDeviceId
 * @param Configuration
 *
 * @return EFI_STATUS EFIAPI
 */
EFI_STATUS
EFIAPI
NoRomsCheckDevice (
  IN  EFI_INCOMPATIBLE_PCI_DEVICE_SUPPORT_PROTOCOL  *This,
  IN  UINTN                                         VendorId,
  IN  UINTN                                         DeviceId,
  IN  UINTN                                         RevisionId,
  IN  UINTN                                         SubsystemVendorId,
  IN  UINTN                                         SubsystemDeviceId,
  OUT VOID                                          **Configuration
  )
{
  NO_ROMS_CONFIGURATION  *NoRomsConfiguration;

  NoRomsConfiguration = AllocateCopyPool (sizeof (mNoRomsConfiguration), &mNoRomsConfiguration);

  if (NULL == NoRomsConfiguration) {
    DEBUG ((DEBUG_ERROR, "%a unable to allocate memory for configuration\n", __FUNCTION__));
  }

  *Configuration = NoRomsConfiguration;
  return EFI_SUCCESS;
}

/**
  The user Entry Point for Application. Publish the Incompatible Pci Device
  protocol.

  @param[in] ImageHandle    The firmware allocated handle for the EFI image.
  @param[in] SystemTable    A pointer to the EFI System Table.

  @retval EFI_SUCCESS       The entry point is executed successfully.
  @retval other             Some error occurs when executing this entry point.

**/
EFI_STATUS
EFIAPI
NoOptionRomsAllowedEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  DEBUG ((DEBUG_INFO, "%a Protocol installer\n", __FUNCTION__));

  Status = gBS->InstallProtocolInterface (
                  &ImageHandle,
                  &gEfiIncompatiblePciDeviceSupportProtocolGuid,
                  EFI_NATIVE_INTERFACE,
                  &mNoRomsProtocol
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Error installing Incompatible Pci Devices protocol. Code=%r", Status));
    ASSERT (FALSE);
  }

  return EFI_SUCCESS;
}
