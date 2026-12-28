/** @file
  Host tests for the Standalone MM Arm Advanced Logger.

  Copyright (c) Microsoft Corporation.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/GoogleTestLib.h>
#include <GoogleTest/Library/MockAdvancedLoggerHdwPortLib.h>

STATIC UINT64  mLogBase;
STATIC UINT32  mLogPages;

extern "C" {
  #undef _PCD_VALUE_PcdAdvancedLoggerBase
  #define _PCD_VALUE_PcdAdvancedLoggerBase  mLogBase
  #undef _PCD_VALUE_PcdAdvancedLoggerPages
  #define _PCD_VALUE_PcdAdvancedLoggerPages  mLogPages

  #include "../AdvancedLoggerLib.c"
}

using namespace testing;

class AdvancedLoggerMmCoreArmTest : public Test {
protected:
  StrictMock<MockAdvancedLoggerHdwPortLib> HwPort;
  alignas (8) UINT8                        Storage[EFI_PAGE_SIZE]{ };
  ADVANCED_LOGGER_INFO *Logger = reinterpret_cast<ADVANCED_LOGGER_INFO *>(Storage);

  void
  SetUp (
    ) override
  {
    mLogBase                 = PA_FROM_PTR (Storage);
    mLogPages                = 1;
    Logger->Signature        = ADVANCED_LOGGER_SIGNATURE;
    Logger->Version          = ADVANCED_LOGGER_INFO_VER;
    Logger->LogBufferOffset  = EXPECTED_LOG_BUFFER_OFFSET (Logger);
    Logger->LogBufferSize    = sizeof (Storage) - Logger->LogBufferOffset;
    Logger->LogCurrentOffset = Logger->LogBufferOffset;
  }
};

TEST_F (AdvancedLoggerMmCoreArmTest, InitializesFixedBufferOnce) {
  Logger->Signature = 0;
  EXPECT_CALL (HwPort, AdvancedLoggerHdwPortInitialize ()).WillOnce (Return (EFI_SUCCESS));
  ASSERT_EQ (AdvancedLoggerGetLoggerInfo (), Logger);
  EXPECT_EQ (Logger->LogBufferSize, sizeof (Storage) - Logger->LogBufferOffset);
  EXPECT_EQ (Logger->LogCurrentOffset, EXPECTED_LOG_BUFFER_OFFSET (Logger));
  EXPECT_EQ (AdvancedLoggerGetLoggerInfo (), Logger);
}

TEST_F (AdvancedLoggerMmCoreArmTest, RejectsBufferLargerThanAllocation) {
  mLogPages = 0;
  EXPECT_EQ (AdvancedLoggerGetLoggerInfo (), nullptr);

  Logger->Signature = 0;
  EXPECT_EQ (AdvancedLoggerGetLoggerInfo (), nullptr);
  EXPECT_EQ (Logger->Signature, 0U);
}

TEST_F (AdvancedLoggerMmCoreArmTest, RejectsInvalidSharedGeometry) {
  Logger->LogBufferSize = sizeof (Storage);
  EXPECT_EQ (AdvancedLoggerGetLoggerInfo (), nullptr);

  Logger->LogBufferSize    = 64;
  Logger->LogCurrentOffset = Logger->LogBufferOffset - 8;
  EXPECT_EQ (AdvancedLoggerGetLoggerInfo (), nullptr);
  Logger->LogCurrentOffset = Logger->LogBufferOffset + Logger->LogBufferSize + 8;
  EXPECT_EQ (AdvancedLoggerGetLoggerInfo (), nullptr);

  Logger->LogCurrentOffset = Logger->LogBufferOffset;
  Logger->LogBufferOffset  = Logger->LogBufferOffset + 8;
  EXPECT_EQ (AdvancedLoggerGetLoggerInfo (), nullptr);
}

TEST_F (AdvancedLoggerMmCoreArmTest, RejectsSizeThatWrapsUint32) {
  // LogBufferOffset + LogBufferSize == 2^32, which wrapped to 0 in 32-bit math.
  Logger->LogBufferSize = MAX_UINT32 - Logger->LogBufferOffset + 1;
  EXPECT_EQ (AdvancedLoggerGetLoggerInfo (), nullptr);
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
