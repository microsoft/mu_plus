/** @file
  Host tests for the MM Advanced Logger access library.

  Copyright (c) Microsoft Corporation.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/GoogleTestLib.h>
#include <string>
#include <vector>

STATIC UINT32  mLogPages;

extern "C" {
  #include <PiDxe.h>
  #include <Library/HobLib.h>

  // C++ rejects the library's implicit VOID * conversion of the HobLib result.
  #define GetFirstGuidHob(Guid)  ((EFI_HOB_GUID_TYPE *)GetFirstGuidHob (Guid))

  #undef _PCD_VALUE_PcdAdvancedLoggerPages
  #define _PCD_VALUE_PcdAdvancedLoggerPages  mLogPages

  #include "../AdvLoggerMmAccessLib.c"
}

using namespace testing;

#define TRANSFER_SIZE  1024
#define GUARD_SIZE     (4 * TRANSFER_SIZE)

class AdvLoggerMmAccessLibTest : public Test {
protected:
  // The guard sits below the log so a read that wraps below the buffer stays in test memory.
  alignas (8) UINT8 Memory[GUARD_SIZE + EFI_PAGE_SIZE]{ };
  ADVANCED_LOGGER_INFO *Logger = reinterpret_cast<ADVANCED_LOGGER_INFO *>(Memory + GUARD_SIZE);
  EFI_GUID Guid{ };
  UINT8 Data[TRANSFER_SIZE];

  void
  SetUp (
    ) override
  {
    mLogPages                = 1;
    Logger->Signature        = ADVANCED_LOGGER_SIGNATURE;
    Logger->Version          = ADVANCED_LOGGER_INFO_VER;
    Logger->LogBufferOffset  = EXPECTED_LOG_BUFFER_OFFSET (Logger);
    Logger->LogBufferSize    = EFI_PAGE_SIZE - Logger->LogBufferOffset;
    Logger->LogCurrentOffset = Logger->LogBufferOffset;
    Cache ();
  }

  VOID
  Cache (
    )
  {
    mLoggerInfo         = Logger;
    mBufferSize         = 0;
    mMaxAddress         = LOG_MAX_ADDRESS (Logger);
    mLoggerTransferSize = TRANSFER_SIZE;
  }

  EFI_STATUS
  Get (
    UINT64  Block,
    UINTN   *Size
    )
  {
    std::string          Text = "V" + std::to_string (Block);
    std::vector<CHAR16>  Name (Text.begin (), Text.end ());

    Name.push_back (L'\0');
    *Size = sizeof (Data);
    return AdvLoggerAccessGetVariable (Name.data (), &Guid, NULL, Size, Data);
  }
};

TEST_F (AdvLoggerMmAccessLibTest, ReadsBlocksWithinBuffer) {
  UINTN  Size;

  Logger->LogBufferSize = Logger->LogBufferSize - (TRANSFER_SIZE / 2);
  Cache ();

  ASSERT_EQ (Get (0, &Size), EFI_SUCCESS);
  EXPECT_EQ (Size, (UINTN)TRANSFER_SIZE);
  EXPECT_EQ (0, memcmp (Data, Memory + GUARD_SIZE, TRANSFER_SIZE));

  ASSERT_EQ (Get (3, &Size), EFI_SUCCESS);
  EXPECT_EQ (Size, (UINTN)(TRANSFER_SIZE / 2));

  EXPECT_EQ (Get (4, &Size), EFI_NOT_FOUND);
}

TEST_F (AdvLoggerMmAccessLibTest, RejectsBlockNumbersThatWrap) {
  UINTN  Size;

  // BlockNumber * TRANSFER_SIZE == 2^N - TRANSFER_SIZE, which wrapped to one block below the buffer.
  EXPECT_EQ (Get (MAX_UINTN / TRANSFER_SIZE, &Size), EFI_NOT_FOUND);
  // BlockNumber * TRANSFER_SIZE overflows UINTN.
  EXPECT_EQ (Get (MAX_UINTN, &Size), EFI_NOT_FOUND);
}

TEST_F (AdvLoggerMmAccessLibTest, RejectsHeaderLargerThanAllocation) {
  UINTN  Size;

  Logger->LogBufferSize = Logger->LogBufferSize + EFI_PAGE_SIZE;
  Cache ();
  EXPECT_EQ (Get (0, &Size), EFI_UNSUPPORTED);
}

TEST_F (AdvLoggerMmAccessLibTest, RejectsHeaderChangedAfterInit) {
  UINTN  Size;

  Logger->LogBufferSize = Logger->LogBufferSize - TRANSFER_SIZE;
  EXPECT_EQ (Get (0, &Size), EFI_UNSUPPORTED);
}

int
main (
  int   argc,
  char  *argv[]
  )
{
  InitGoogleTest (&argc, argv);
  return RUN_ALL_TESTS ();
}
