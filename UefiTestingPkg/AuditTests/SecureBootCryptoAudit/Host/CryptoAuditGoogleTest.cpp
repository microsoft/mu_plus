/** @file
  Exercise production Secure Boot audit logic without firmware services.

  Copyright (c) Microsoft Corporation.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/GoogleTestLib.h>
#include <GoogleTest/Library/MockUefiRuntimeServicesTableLib.h>

#include <string>
#include <vector>

extern "C" {
  #include <Uefi.h>
  #include <Guid/CryptoIndicatorTable.h>
  #include <Guid/ImageAuthentication.h>
  #include <Library/BaseLib.h>
  #include <Library/BaseMemoryLib.h>
  #include <Library/MemoryAllocationLib.h>
  #include <Library/PrintLib.h>
  #include <Library/UnitTestLib.h>

  #include "../UEFI/AuditScenario.h"
  #include "../UEFI/CapabilityPath.h"
  #include "../UEFI/EcitClaimRegistry.h"
  #include "../UEFI/EcitEvidence.h"
  #include "../UEFI/EcitTable.h"
  #include "../UEFI/SecureBootState.h"
}

STATIC std::vector<std::string>  mEvidence;

extern "C"
VOID
EFIAPI
CryptoAuditTestLog (
  IN UINTN        ErrorLevel,
  IN CONST CHAR8  *Format,
  ...
  )
{
  VA_LIST  Marker;
  CHAR8    Line[1024];

  EXPECT_TRUE (
    (ErrorLevel == static_cast<UINTN> (UNIT_TEST_LOG_LEVEL_INFO)) ||
    (ErrorLevel == static_cast<UINTN> (UNIT_TEST_LOG_LEVEL_ERROR))
    );
  VA_START (Marker, Format);
  AsciiVSPrint (Line, sizeof (Line), Format, Marker);
  VA_END (Marker);
  mEvidence.emplace_back (Line);
}

class CryptoAuditTest : public testing::Test {
protected:
  struct {
    EFI_CRYPTO_INDICATOR_TABLE    Header;
    UINT8                         Payload[4096];
  } Table;
  ECIT_CLAIM_RESULT Claims[EcitClaimCount];
  ECIT_COVERAGE_STATE Coverage[EcitClaimCount];

  void
  SetUp (
    ) override
  {
    ZeroMem (&Table, sizeof (Table));
    CopyMem (Table.Header.Signature, "ECIT", sizeof (Table.Header.Signature));
    Table.Header.Version = EFI_CRYPTO_INDICATOR_TABLE_VERSION;
    Table.Header.Length  = sizeof (Table.Header);
    InitializeEcitClaimResults (Claims, ARRAY_SIZE (Claims));
    for (auto &Row : Coverage) {
      Row = EcitCoverageNotTested;
    }

    mEvidence.clear ();
  }

  void
  AddEntry (
    CONST EFI_GUID  &Feature,
    CONST VOID      *Payload,
    UINTN           PayloadSize
    )
  {
    UINTN  Length = ALIGN_VALUE (sizeof (EFI_CRYPTO_INDICATOR_ENTRY) + PayloadSize, 8);

    ASSERT_LE (Table.Header.Length + Length, sizeof (Table));
    auto  Entry = reinterpret_cast<EFI_CRYPTO_INDICATOR_ENTRY *>(
                                                                 reinterpret_cast<UINT8 *>(&Table) + Table.Header.Length
                                                                 );

    Entry->FeatureIdentifier = Feature;
    Entry->EntryLength       = static_cast<UINT16> (Length);
    CopyMem (Entry + 1, Payload, PayloadSize);
    Table.Header.Length += static_cast<UINT32> (Length);
    Table.Header.NumberOfEntries++;
    Table.Header.Checksum = 0;
    Table.Header.Checksum = CalculateCheckSum8 (
                              reinterpret_cast<CONST UINT8 *>(&Table),
                              Table.Header.Length
                              );
    ASSERT_EQ (ValidateEcitTable (&Table, Table.Header.Length), EFI_SUCCESS);
  }

  void
  AddOids (
    CONST EFI_GUID     &Feature,
    CONST std::string  &Oids
    )
  {
    AddEntry (Feature, Oids.data (), Oids.size ());
  }
};

TEST_F (CryptoAuditTest, MatchesExactBoundedOidTokens) {
  AddOids (
    gEfiEcitFeatureSbImageVerificationGuid,
    ",1.2.840.113549.1.1.110,2.16.840.1.101.3.4.2.1"
    );
  ASSERT_EQ (PopulateEcitClaimStates (&Table.Header, Claims, EcitClaimCount), EFI_SUCCESS);
  EXPECT_EQ (Claims[EcitImageVerificationRsaSha256].Claim, EcitClaimAbsent);
  EXPECT_EQ (Claims[EcitImageVerificationSha256].Claim, EcitClaimAdvertised);
  EXPECT_EQ (Claims[EcitDbUpdateVerificationSha256].Claim, EcitClaimAbsent);
  EXPECT_EQ (GetAdvertisedImageAlgorithmMask (Claims, EcitClaimCount), 0);
}

TEST_F (CryptoAuditTest, StopsOidParsingAtNullPadding) {
  CONST CHAR8  Oids[] = "1.2.840.113549.1.1.11\0,2.16.840.1.101.3.4.3.19";

  AddEntry (gEfiEcitFeatureSbImageVerificationGuid, Oids, sizeof (Oids));
  ASSERT_EQ (PopulateEcitClaimStates (&Table.Header, Claims, EcitClaimCount), EFI_SUCCESS);
  EXPECT_EQ (Claims[EcitImageVerificationRsaSha256].Claim, EcitClaimAdvertised);
  EXPECT_EQ (Claims[EcitImageVerificationMldsa87].Claim, EcitClaimAbsent);
}

TEST_F (CryptoAuditTest, RequiresSignatureAndDigestInTheSameEntry) {
  AddOids (gEfiEcitFeatureSbImageVerificationGuid, "1.2.840.113549.1.1.11");
  AddOids (gEfiEcitFeatureSbDatabaseUpdateVerificationGuid, "2.16.840.1.101.3.4.2.1");
  ASSERT_EQ (PopulateEcitClaimStates (&Table.Header, Claims, EcitClaimCount), EFI_SUCCESS);
  EXPECT_EQ (Claims[EcitImageVerificationRsaSha256].Claim, EcitClaimAdvertised);
  EXPECT_EQ (Claims[EcitImageVerificationRsaSha256Profile].Claim, EcitClaimAbsent);
  EXPECT_EQ (Claims[EcitDbUpdateVerificationRsaSha256Profile].Claim, EcitClaimAbsent);
}

TEST_F (CryptoAuditTest, MatchesGuidClaimsAcrossRepeatedRevocationEntries) {
  AddEntry (gEfiEcitFeatureSbImageRevocationGuid, &gEfiCertX509Guid, sizeof (EFI_GUID));
  AddEntry (gEfiEcitFeatureSbImageRevocationGuid, &gEfiCertV2X509Guid, sizeof (EFI_GUID));
  AddEntry (gEfiEcitFeatureSbImageAuthorizationGuid, &gEfiCertSha256Guid, sizeof (EFI_GUID));
  ASSERT_EQ (PopulateEcitClaimStates (&Table.Header, Claims, EcitClaimCount), EFI_SUCCESS);
  EXPECT_EQ (Claims[EcitImageRevocationX509V1].Claim, EcitClaimAdvertised);
  EXPECT_EQ (Claims[EcitImageRevocationX509V2].Claim, EcitClaimAdvertised);
  EXPECT_EQ (Claims[EcitImageAuthorizationX509V1].Claim, EcitClaimAbsent);
  EXPECT_EQ (Claims[EcitImageAuthorizationHashV1Sha256].Claim, EcitClaimAdvertised);
}

TEST_F (CryptoAuditTest, EmptyGuidPayloadDoesNotAdvertiseAClaim) {
  AddOids (gEfiEcitFeatureSbDatabaseUpdateAuthorizationGuid, "");
  ASSERT_EQ (PopulateEcitClaimStates (&Table.Header, Claims, EcitClaimCount), EFI_SUCCESS);
  EXPECT_EQ (Claims[EcitDbUpdateAuthorizationX509].Claim, EcitClaimAbsent);
}

TEST_F (CryptoAuditTest, RejectsInvalidRegistryInputsWithoutChangingResults) {
  EXPECT_EQ (PopulateEcitClaimStates (NULL, Claims, EcitClaimCount), EFI_INVALID_PARAMETER);
  EXPECT_EQ (PopulateEcitClaimStates (&Table.Header, NULL, EcitClaimCount), EFI_INVALID_PARAMETER);
  EXPECT_EQ (PopulateEcitClaimStates (&Table.Header, Claims, EcitClaimCount - 1), EFI_INVALID_PARAMETER);
  for (auto &Claim : Claims) {
    EXPECT_EQ (Claim.Claim, EcitClaimUnknown);
    EXPECT_EQ (Claim.Observation, EcitObservationNotTested);
    EXPECT_EQ (Claim.ObservationStatus, EFI_NOT_READY);
  }
}

TEST_F (CryptoAuditTest, FindsOnlyFeatureScopedExactClaimIdentifiers) {
  EXPECT_EQ (
    FindEcitOidClaim (&gEfiEcitFeatureSbImageVerificationGuid, "1.2.840.113549.1.1.11"),
    EcitImageVerificationRsaSha256
    );
  EXPECT_EQ (
    FindEcitOidPairClaim (
      &gEfiEcitFeatureSbDatabaseUpdateVerificationGuid,
      "2.16.840.1.101.3.4.3.19",
      "2.16.840.1.101.3.4.2.3"
      ),
    EcitDbUpdateVerificationMldsa87Sha512Profile
    );
  EXPECT_EQ (
    FindEcitOidPairClaim (
      &gEfiEcitFeatureSbImageVerificationGuid,
      "1.2.840.113549.1.1.11",
      "2.16.840.1.101.3.4.2.3"
      ),
    EcitClaimCount
    );
  EXPECT_EQ (
    FindEcitSignatureListClaim (&gEfiEcitFeatureSbImageRevocationGuid, &gEfiCertV2X509Guid),
    EcitImageRevocationX509V2
    );
  EXPECT_EQ (
    FindEcitSignatureListClaim (&gEfiEcitFeatureSbImageVerificationGuid, &gEfiCertX509Guid),
    EcitClaimCount
    );
  EXPECT_EQ (FindEcitOidClaim (NULL, "1.2.3"), EcitClaimCount);
  EXPECT_EQ (FindEcitOidClaim (&gEfiEcitFeatureSbImageVerificationGuid, NULL), EcitClaimCount);
  EXPECT_EQ (FindEcitOidPairClaim (NULL, "1.2.3", "1.2.4"), EcitClaimCount);
  EXPECT_EQ (FindEcitOidPairClaim (&gEfiEcitFeatureSbImageVerificationGuid, NULL, "1.2.4"), EcitClaimCount);
  EXPECT_EQ (FindEcitOidPairClaim (&gEfiEcitFeatureSbImageVerificationGuid, "1.2.3", NULL), EcitClaimCount);
  EXPECT_EQ (FindEcitSignatureListClaim (NULL, &gEfiCertX509Guid), EcitClaimCount);
  EXPECT_EQ (FindEcitSignatureListClaim (&gEfiEcitFeatureSbImageAuthorizationGuid, NULL), EcitClaimCount);
}

TEST_F (CryptoAuditTest, SuccessfulObservationCannotBeOverwrittenByLaterFailure) {
  CONST ECIT_CLAIM_ID  Ids[] = {
    EcitImageVerificationRsaSha256,
    EcitImageVerificationSha256
  };

  RecordEcitClaimObservations (Claims, EcitClaimCount, Ids, ARRAY_SIZE (Ids), EcitObservationFailure, EFI_DEVICE_ERROR);
  EXPECT_EQ (Claims[Ids[0]].ObservationStatus, EFI_DEVICE_ERROR);
  RecordEcitClaimObservation (Claims, EcitClaimCount, Ids[0], EcitObservationSuccess, EFI_SUCCESS);
  RecordEcitClaimObservations (Claims, EcitClaimCount, Ids, ARRAY_SIZE (Ids), EcitObservationInconclusive, EFI_NOT_READY);
  EXPECT_EQ (Claims[Ids[0]].Observation, EcitObservationSuccess);
  EXPECT_EQ (Claims[Ids[0]].ObservationStatus, EFI_SUCCESS);
  EXPECT_EQ (Claims[Ids[1]].Observation, EcitObservationInconclusive);
  EXPECT_EQ (Claims[Ids[1]].ObservationStatus, EFI_NOT_READY);
  EXPECT_EQ (Claims[EcitDbUpdateAuthorizationX509].Observation, EcitObservationNotTested);
  RecordEcitClaimObservation (NULL, EcitClaimCount, Ids[0], EcitObservationFailure, EFI_DEVICE_ERROR);
  RecordEcitClaimObservation (Claims, EcitClaimCount, EcitClaimCount, EcitObservationFailure, EFI_DEVICE_ERROR);
  RecordEcitClaimObservations (Claims, EcitClaimCount, NULL, 1, EcitObservationFailure, EFI_DEVICE_ERROR);
  EXPECT_EQ (Claims[Ids[0]].Observation, EcitObservationSuccess);
}

TEST_F (CryptoAuditTest, UpdateGateRequiresAuthorizationDigestAndExactProfile) {
  AddEntry (gEfiEcitFeatureSbDatabaseUpdateAuthorizationGuid, &gEfiCertX509Guid, sizeof (EFI_GUID));
  AddOids (
    gEfiEcitFeatureSbDatabaseUpdateVerificationGuid,
    "1.2.840.113549.1.1.11,1.2.840.10045.4.3.2,2.16.840.1.101.3.4.3.19,"
    "2.16.840.1.101.3.4.2.1,2.16.840.1.101.3.4.2.3"
    );
  ASSERT_EQ (PopulateEcitClaimStates (&Table.Header, Claims, EcitClaimCount), EFI_SUCCESS);
  EXPECT_EQ (GetAdvertisedUpdateAlgorithmMask (Claims, EcitClaimCount), AUDIT_IMAGE_ALGORITHM_ALL);

  CONST ECIT_CLAIM_ID  Required[] = {
    EcitDbUpdateAuthorizationX509,
    EcitDbUpdateVerificationRsaSha256,
    EcitDbUpdateVerificationSha256,
    EcitDbUpdateVerificationRsaSha256Profile
  };

  for (auto Id : Required) {
    Claims[Id].Claim = EcitClaimAbsent;
    EXPECT_EQ (GetAdvertisedUpdateAlgorithmMask (Claims, EcitClaimCount) & AUDIT_IMAGE_ALGORITHM_RSA, 0);
    Claims[Id].Claim = EcitClaimAdvertised;
  }

  Claims[EcitDbUpdateVerificationSha512].Claim = EcitClaimAbsent;
  EXPECT_EQ (
    GetAdvertisedUpdateAlgorithmMask (Claims, EcitClaimCount),
    AUDIT_IMAGE_ALGORITHM_RSA | AUDIT_IMAGE_ALGORITHM_ECDSA
    );
  EXPECT_EQ (GetAdvertisedUpdateAlgorithmMask (NULL, EcitClaimCount), 0);
  EXPECT_EQ (GetAdvertisedUpdateAlgorithmMask (Claims, EcitClaimCount - 1), 0);
}

TEST_F (CryptoAuditTest, ImageGateSelectsOnlyAdvertisedSignatureAlgorithms) {
  Claims[EcitImageVerificationRsaSha256].Claim = EcitClaimAdvertised;
  Claims[EcitImageVerificationMldsa87].Claim   = EcitClaimAdvertised;
  Claims[EcitImageVerificationSha256].Claim    = EcitClaimAdvertised;
  EXPECT_EQ (
    GetAdvertisedImageAlgorithmMask (Claims, EcitClaimCount),
    AUDIT_IMAGE_ALGORITHM_RSA | AUDIT_IMAGE_ALGORITHM_ML_DSA
    );
  Claims[EcitImageVerificationEcdsaSha256].Claim = EcitClaimAdvertised;
  EXPECT_EQ (GetAdvertisedImageAlgorithmMask (Claims, EcitClaimCount), AUDIT_IMAGE_ALGORITHM_ALL);
  EXPECT_EQ (GetAdvertisedImageAlgorithmMask (NULL, EcitClaimCount), 0);
  EXPECT_EQ (GetAdvertisedImageAlgorithmMask (Claims, EcitClaimCount - 1), 0);
}

TEST_F (CryptoAuditTest, CapabilityPathOrdersEveryMaskAndHonorsProbeAll) {
  CONST UINT8            Order[] = {
    AUDIT_IMAGE_ALGORITHM_RSA,
    AUDIT_IMAGE_ALGORITHM_ECDSA,
    AUDIT_IMAGE_ALGORITHM_ML_DSA
  };
  AUDIT_CAPABILITY_PATH  Path;

  for (UINT8 Mask = 0; Mask <= AUDIT_IMAGE_ALGORITHM_ALL; Mask++) {
    SetMem (&Path, sizeof (Path), 0xFF);
    ASSERT_EQ (BuildImageCapabilityPath (Mask, FALSE, &Path), (Mask == 0) ? EFI_NOT_FOUND : EFI_SUCCESS);
    UINTN  Index = 0;
    for (auto Algorithm : Order) {
      if ((Mask & Algorithm) != 0) {
        EXPECT_EQ (Path.Algorithms[Index++], Algorithm);
      }
    }

    EXPECT_EQ (Path.Count, Index);
    for ( ; Index < ARRAY_SIZE (Path.Algorithms); Index++) {
      EXPECT_EQ (Path.Algorithms[Index], 0);
    }

    ASSERT_EQ (BuildImageCapabilityPath (Mask, TRUE, &Path), EFI_SUCCESS);
    EXPECT_EQ (Path.Count, ARRAY_SIZE (Order));
    EXPECT_EQ (CompareMem (Path.Algorithms, Order, sizeof (Order)), 0);
  }

  SetMem (&Path, sizeof (Path), 0xA5);
  EXPECT_EQ (BuildImageCapabilityPath (BIT7, TRUE, &Path), EFI_INVALID_PARAMETER);
  EXPECT_EQ (Path.Count, 0xA5);
  EXPECT_EQ (BuildImageCapabilityPath (0, FALSE, NULL), EFI_INVALID_PARAMETER);
}

TEST_F (CryptoAuditTest, ProfileCountsKeepUntestedProfilesInTheDenominator) {
  AddOids (
    gEfiEcitFeatureSbImageVerificationGuid,
    "1.2.840.113549.1.1.11,2.16.840.1.101.3.4.3.19,"
    "2.16.840.1.101.3.4.2.1,2.16.840.1.101.3.4.2.3"
    );
  ECIT_PROFILE_COUNTS  Counts;

  Coverage[EcitImageVerificationRsaSha256Profile] = EcitCoverageVerified;
  ASSERT_EQ (
    GetEcitProfileCounts (&Table.Header, &gEfiEcitFeatureSbImageVerificationGuid, Coverage, &Counts),
    EFI_SUCCESS
    );
  EXPECT_EQ (Counts.Advertised, 4U);
  EXPECT_EQ (Counts.Tested, 1U);
  EXPECT_EQ (Counts.NotTested, 3U);
  EXPECT_EQ (Counts.Mismatches, 0U);
  Coverage[EcitImageVerificationMldsa87Sha512Profile] = EcitCoverageOverReported;
  ASSERT_EQ (
    GetEcitProfileCounts (&Table.Header, &gEfiEcitFeatureSbImageVerificationGuid, Coverage, &Counts),
    EFI_SUCCESS
    );
  EXPECT_EQ (Counts.NotTested, 2U);
  EXPECT_EQ (Counts.Mismatches, 1U);
  Coverage[EcitImageVerificationMldsa87Sha512Profile] = EcitCoverageNotIndependentlyVerifiable;
  ASSERT_EQ (
    GetEcitProfileCounts (&Table.Header, &gEfiEcitFeatureSbImageVerificationGuid, Coverage, &Counts),
    EFI_SUCCESS
    );
  EXPECT_EQ (Counts.NotTested, 3U);
  EXPECT_EQ (Counts.Mismatches, 0U);
}

TEST_F (CryptoAuditTest, ProfileCountsIgnoreUnknownEmptyAndOversizedOidTokens) {
  AddOids (gEfiEcitFeatureSbImageAuthorizationGuid, "");
  AddOids (
    gEfiEcitFeatureSbImageVerificationGuid,
    ",9.9.9," + std::string (64, '1') + ",1.2.840.113549.1.1.11,2.16.840.1.101.3.4.2.1"
    );
  ECIT_PROFILE_COUNTS  Counts;

  ASSERT_EQ (
    GetEcitProfileCounts (&Table.Header, &gEfiEcitFeatureSbImageVerificationGuid, Coverage, &Counts),
    EFI_SUCCESS
    );
  EXPECT_EQ (Counts.Advertised, 1U);
  EXPECT_EQ (Counts.NotTested, 1U);
}

TEST_F (CryptoAuditTest, ProfileCountsRejectInvalidArgumentsAndTruncatedEntries) {
  ECIT_PROFILE_COUNTS  Counts;
  auto                 Feature = &gEfiEcitFeatureSbImageVerificationGuid;

  EXPECT_EQ (GetEcitProfileCounts (NULL, Feature, Coverage, &Counts), EFI_INVALID_PARAMETER);
  EXPECT_EQ (GetEcitProfileCounts (&Table.Header, NULL, Coverage, &Counts), EFI_INVALID_PARAMETER);
  EXPECT_EQ (GetEcitProfileCounts (&Table.Header, Feature, NULL, &Counts), EFI_INVALID_PARAMETER);
  EXPECT_EQ (GetEcitProfileCounts (&Table.Header, Feature, Coverage, NULL), EFI_INVALID_PARAMETER);
  EXPECT_EQ (GetEcitProfileCounts (&Table.Header, Feature, Coverage, &Counts), EFI_NOT_FOUND);
  Table.Header.NumberOfEntries = 1;
  EXPECT_EQ (GetEcitProfileCounts (&Table.Header, Feature, Coverage, &Counts), EFI_COMPROMISED_DATA);
  Table.Header.Length++;
  EXPECT_EQ (GetEcitProfileCounts (&Table.Header, Feature, Coverage, &Counts), EFI_COMPROMISED_DATA);
  Table.Header.Length += sizeof (EFI_CRYPTO_INDICATOR_ENTRY);
  auto  Entry = reinterpret_cast<EFI_CRYPTO_INDICATOR_ENTRY *>(Table.Payload);

  Entry->EntryLength = sizeof (*Entry) - 1;
  EXPECT_EQ (GetEcitProfileCounts (&Table.Header, Feature, Coverage, &Counts), EFI_COMPROMISED_DATA);
  Entry->EntryLength = static_cast<UINT16> (Table.Header.Length);
  EXPECT_EQ (GetEcitProfileCounts (&Table.Header, Feature, Coverage, &Counts), EFI_COMPROMISED_DATA);
}

TEST_F (CryptoAuditTest, MissingTableStillEmitsACompleteEvidenceEnvelope) {
  LogEcitEvidence (NULL, EFI_NOT_FOUND);
  ASSERT_EQ (mEvidence.size (), 2U);
  EXPECT_EQ (mEvidence[0].find ("[ECIT_V2] t=begin features=0 parse=0x"), 0U);
  EXPECT_EQ (mEvidence[1], "[ECIT_V2] t=end features=0 records=2\r\n");
}

TEST_F (CryptoAuditTest, EvidenceEmitsExactOidsAndDerivedProfileCounts) {
  AddOids (
    gEfiEcitFeatureSbImageVerificationGuid,
    "1.2.840.113549.1.1.11,2.16.840.1.101.3.4.2.1,2.16.840.1.101.3.4.2.3"
    );
  LogEcitEvidence (&Table.Header, EFI_SUCCESS);
  ASSERT_EQ (mEvidence.size (), 5U);
  EXPECT_NE (mEvidence[1].find ("kind=OIDS\r\n"), std::string::npos);
  EXPECT_EQ (
    mEvidence[2],
    "[ECIT_V2] t=ads f=1 k=OID v=1.2.840.113549.1.1.11,2.16.840.1.101.3.4.2.1,2.16.840.1.101.3.4.2.3\r\n"
    );
  EXPECT_EQ (mEvidence[3], "[ECIT_V2] t=derived f=1 advertised=2 modeled=1 unmodeled=1\r\n");
  EXPECT_EQ (mEvidence[4], "[ECIT_V2] t=end features=1 records=5\r\n");
}

TEST_F (CryptoAuditTest, EvidenceChunksGuidValuesAndPreservesOpaqueFeatures) {
  EFI_GUID  Guids[12];

  for (auto &Guid : Guids) {
    Guid = gEfiCertX509Guid;
  }

  AddEntry (gEfiEcitFeatureSbImageAuthorizationGuid, Guids, sizeof (Guids));
  AddOids (gEfiEcitFeatureEsrtFirmwareUpdateGuid, "opaque");
  LogEcitEvidence (&Table.Header, EFI_SUCCESS);
  ASSERT_EQ (mEvidence.size (), 6U);
  CHAR8  GuidText[37];

  AsciiSPrint (GuidText, sizeof (GuidText), "%g", &gEfiCertX509Guid);
  std::string  AllValues;

  for (UINTN Index = 2; Index <= 3; Index++) {
    CONST std::string  Prefix = "[ECIT_V2] t=ads f=1 k=GUID v=";

    ASSERT_EQ (mEvidence[Index].find (Prefix), 0U);
    AllValues += mEvidence[Index].substr (Prefix.size (), mEvidence[Index].size () - Prefix.size () - 2);
    if (Index == 2) {
      AllValues += ",";
    }
  }

  std::string  Expected = GuidText;

  for (UINTN Index = 1; Index < ARRAY_SIZE (Guids); Index++) {
    Expected += std::string (",") + GuidText;
  }

  EXPECT_EQ (AllValues, Expected);
  EXPECT_NE (mEvidence[4].find ("kind=OPAQUE\r\n"), std::string::npos);
  EXPECT_EQ (mEvidence[5], "[ECIT_V2] t=end features=2 records=6\r\n");
}

TEST_F (CryptoAuditTest, EvidenceSkipsInvalidOidTokensWithoutInventingProfiles) {
  AddOids (gEfiEcitFeatureSystemFirmwareUpdateGuid, "," + std::string (64, '1') + ",9.9.9");
  LogEcitEvidence (&Table.Header, EFI_SUCCESS);
  ASSERT_EQ (mEvidence.size (), 5U);
  EXPECT_EQ (mEvidence[2], "[ECIT_V2] t=ads f=1 k=OID v=9.9.9\r\n");
  EXPECT_EQ (mEvidence[3], "[ECIT_V2] t=derived f=1 advertised=0 modeled=0 unmodeled=0\r\n");
}

TEST_F (CryptoAuditTest, EvidenceDoesNotReadAnIncompleteGuid) {
  CONST UINT8  Payload[8] = { 0 };

  AddEntry (gEfiEcitFeatureSbImageAuthorizationGuid, Payload, sizeof (Payload));
  std::vector<UINT8>  BoundedTable (Table.Header.Length);

  CopyMem (BoundedTable.data (), &Table, BoundedTable.size ());
  LogEcitEvidence (reinterpret_cast<CONST EFI_CRYPTO_INDICATOR_TABLE *>(BoundedTable.data ()), EFI_SUCCESS);
  ASSERT_EQ (mEvidence.size (), 3U);
  EXPECT_NE (mEvidence[1].find ("kind=GUIDS\r\n"), std::string::npos);
  EXPECT_EQ (mEvidence[2], "[ECIT_V2] t=end features=1 records=3\r\n");
}

TEST_F (CryptoAuditTest, EvidenceEmitsCompleteGuidsBeforeAnIncompleteTail) {
  UINT8  Payload[sizeof (EFI_GUID) + 8] = { 0 };

  CopyMem (Payload, &gEfiCertX509Guid, sizeof (EFI_GUID));
  AddEntry (gEfiEcitFeatureSbImageAuthorizationGuid, Payload, sizeof (Payload));
  std::vector<UINT8>  BoundedTable (Table.Header.Length);

  CopyMem (BoundedTable.data (), &Table, BoundedTable.size ());
  LogEcitEvidence (reinterpret_cast<CONST EFI_CRYPTO_INDICATOR_TABLE *>(BoundedTable.data ()), EFI_SUCCESS);
  ASSERT_EQ (mEvidence.size (), 4U);
  CHAR8  Expected[128];

  AsciiSPrint (Expected, sizeof (Expected), "[ECIT_V2] t=ads f=1 k=GUID v=%g\n", &gEfiCertX509Guid);
  EXPECT_EQ (mEvidence[2], Expected);
  EXPECT_EQ (mEvidence[3], "[ECIT_V2] t=end features=1 records=4\r\n");
}

struct MockAuditVariableAccess {
  MOCK_INTERFACE_DECLARATION (MockAuditVariableAccess);

  MOCK_FUNCTION_DECLARATION (
    EFI_STATUS,
    ReadVariable,
    (IN CONST CHAR16 *Name,
     IN CONST EFI_GUID *Guid,
     OUT UINT32 *Attributes,
     OUT UINT8 **Data,
     OUT UINTN *DataSize)
    );
};

MOCK_INTERFACE_DEFINITION (MockAuditVariableAccess);
MOCK_FUNCTION_DEFINITION (MockAuditVariableAccess, ReadVariable, 5, );

class AuditScenarioTest : public testing::Test {
protected:
  testing::StrictMock<MockAuditVariableAccess> Variables;
  testing::StrictMock<MockUefiRuntimeServicesTableLib> Runtime;
  CONST CHAR16 VariableName[3]   = { 'd', 'b', 0 };
  CONST UINT8 Before[2]          = { 0x11, 0x22 };
  CONST UINT8 After[2]           = { 0x33, 0x44 };
  CONST UINT8 Update[3]          = { 0x55, 0x66, 0x77 };
  CONST ECIT_CLAIM_ID Covered[2] = {
    EcitDbUpdateVerificationRsaSha256,
    EcitDbUpdateVerificationSha256
  };
  ECIT_CLAIM_RESULT Claims[EcitClaimCount];
  AUDIT_AUTH_VARIABLE_SCENARIO Scenario;

  void
  SetUp (
    ) override
  {
    InitializeEcitClaimResults (Claims, ARRAY_SIZE (Claims));
    mEvidence.clear ();
    Scenario = {
      "host-scenario",
      VariableName,
      &gEfiImageSecurityDatabaseGuid,
      SECURE_BOOT_KEY_ATTRIBUTES,
      Update,
      sizeof (Update),
      EFI_SUCCESS,
      Before,
      sizeof (Before),
      SECURE_BOOT_KEY_ATTRIBUTES,
      After,
      sizeof (After),
      SECURE_BOOT_KEY_ATTRIBUTES,
      TRUE,
      Covered,
      ARRAY_SIZE (Covered)
    };
  }

  void
  ExpectRead (
    CONST UINT8  *Data,
    UINTN        DataSize,
    EFI_STATUS   Status     = EFI_SUCCESS,
    UINT32       Attributes = SECURE_BOOT_KEY_ATTRIBUTES
    )
  {
    EXPECT_CALL (
      Variables,
      ReadVariable (Scenario.VariableName, Scenario.VendorGuid, testing::_, testing::_, testing::_)
      ).WillOnce (
          [ = ] (CONST CHAR16 *, CONST EFI_GUID *, UINT32 *ReadAttributes, UINT8 **Buffer, UINTN *BufferSize) -> EFI_STATUS {
      *ReadAttributes = 0;
      *Buffer         = NULL;
      *BufferSize     = 0;
      if (EFI_ERROR (Status)) {
        return Status;
      }

      *Buffer = static_cast<UINT8 *> (AllocateCopyPool (DataSize, Data));
      EXPECT_NE (*Buffer, nullptr);
      if (*Buffer == NULL) {
        return EFI_OUT_OF_RESOURCES;
      }

      *ReadAttributes = Attributes;
      *BufferSize     = DataSize;
      return EFI_SUCCESS;
    }
          );
  }

  void
  ExpectUpdate (
    EFI_STATUS  Status = EFI_SUCCESS
    )
  {
    EXPECT_CALL (
      Runtime,
      gRT_SetVariable (
        testing::Eq (Scenario.VariableName),
        testing::Eq (Scenario.VendorGuid),
        Scenario.Attributes,
        Scenario.AuthenticatedUpdateSize,
        testing::Eq (Scenario.AuthenticatedUpdate)
        )
      ).WillOnce (testing::Return (Status));
  }

  void
  CheckResult (
    EFI_STATUS              Status,
    ECIT_OBSERVATION_STATE  Observation
    )
  {
    EXPECT_EQ (ExecuteAuthVariableScenario (&Scenario, Claims, ARRAY_SIZE (Claims)), Status);
    for (auto Claim : Covered) {
      EXPECT_EQ (Claims[Claim].Observation, Observation);
      EXPECT_EQ (Claims[Claim].ObservationStatus, Status);
    }

    EXPECT_EQ (Claims[EcitImageVerificationSha256].Observation, EcitObservationNotTested);
  }
};

TEST_F (AuditScenarioTest, RejectsInvalidDefinitionsWithoutVariableAccess) {
  EXPECT_EQ (ExecuteAuthVariableScenario (NULL, Claims, ARRAY_SIZE (Claims)), EFI_INVALID_PARAMETER);
  EXPECT_EQ (ExecuteAuthVariableScenario (&Scenario, NULL, 0), EFI_INVALID_PARAMETER);

  AUDIT_AUTH_VARIABLE_SCENARIO  Invalid[5] = { Scenario, Scenario, Scenario, Scenario, Scenario };

  Invalid[0].ScenarioId          = NULL;
  Invalid[1].VariableName        = NULL;
  Invalid[2].VendorGuid          = NULL;
  Invalid[3].AuthenticatedUpdate = NULL;
  Invalid[4].CoveredClaims       = NULL;
  for (auto &Definition : Invalid) {
    EXPECT_EQ (ExecuteAuthVariableScenario (&Definition, Claims, ARRAY_SIZE (Claims)), EFI_INVALID_PARAMETER);
  }
}

TEST_F (AuditScenarioTest, FailedPreconditionNeverCallsSetVariable) {
  Scenario.ExpectedBefore = After;
  ExpectRead (Before, sizeof (Before));
  CheckResult (EFI_COMPROMISED_DATA, EcitObservationInconclusive);
}

TEST_F (AuditScenarioTest, SuccessfulUpdateRecordsOnlyCoveredClaims) {
  testing::InSequence  Sequence;

  ExpectRead (Before, sizeof (Before));
  ExpectUpdate ();
  ExpectRead (After, sizeof (After));
  CheckResult (EFI_SUCCESS, EcitObservationSuccess);
}

TEST_F (AuditScenarioTest, CreatesAnAbsentVariable) {
  testing::InSequence  Sequence;

  Scenario.ExpectedBefore     = NULL;
  Scenario.ExpectedBeforeSize = 0;
  ExpectRead (NULL, 0, EFI_NOT_FOUND);
  ExpectUpdate ();
  ExpectRead (After, sizeof (After));
  CheckResult (EFI_SUCCESS, EcitObservationSuccess);
}

TEST_F (AuditScenarioTest, DeletesAnExistingVariable) {
  testing::InSequence  Sequence;

  Scenario.ExpectedAfter     = NULL;
  Scenario.ExpectedAfterSize = 0;
  ExpectRead (Before, sizeof (Before));
  ExpectUpdate ();
  ExpectRead (NULL, 0, EFI_NOT_FOUND);
  CheckResult (EFI_SUCCESS, EcitObservationSuccess);
}

TEST_F (AuditScenarioTest, ExpectedRejectionPreservesAnExistingVariable) {
  testing::InSequence  Sequence;

  Scenario.ExpectedStatus = EFI_SECURITY_VIOLATION;
  Scenario.ExpectedAfter  = Before;
  Scenario.ExpectMutation = FALSE;
  ExpectRead (Before, sizeof (Before));
  ExpectUpdate (EFI_SECURITY_VIOLATION);
  ExpectRead (Before, sizeof (Before));
  CheckResult (EFI_SUCCESS, EcitObservationSuccess);
}

TEST_F (AuditScenarioTest, ExpectedRejectionPreservesAnAbsentVariable) {
  testing::InSequence  Sequence;

  Scenario.ExpectedStatus     = EFI_SECURITY_VIOLATION;
  Scenario.ExpectedBefore     = NULL;
  Scenario.ExpectedBeforeSize = 0;
  Scenario.ExpectedAfter      = NULL;
  Scenario.ExpectedAfterSize  = 0;
  Scenario.ExpectMutation     = FALSE;
  ExpectRead (NULL, 0, EFI_NOT_FOUND);
  ExpectUpdate (EFI_SECURITY_VIOLATION);
  ExpectRead (NULL, 0, EFI_NOT_FOUND);
  CheckResult (EFI_SUCCESS, EcitObservationSuccess);
}

TEST_F (AuditScenarioTest, RejectsMutationEvenWhenPostconditionAndStatusMatch) {
  testing::InSequence  Sequence;

  Scenario.ExpectedStatus = EFI_SECURITY_VIOLATION;
  Scenario.ExpectMutation = FALSE;
  ExpectRead (Before, sizeof (Before));
  ExpectUpdate (EFI_SECURITY_VIOLATION);
  ExpectRead (After, sizeof (After));
  CheckResult (EFI_COMPROMISED_DATA, EcitObservationFailure);
}

TEST_F (AuditScenarioTest, RejectsAttributeMutationEvenWhenPostconditionMatches) {
  testing::InSequence  Sequence;

  Scenario.ExpectedStatus           = EFI_SECURITY_VIOLATION;
  Scenario.ExpectedAfter            = Before;
  Scenario.ExpectedAfterAttributes ^= EFI_VARIABLE_RUNTIME_ACCESS;
  Scenario.ExpectMutation           = FALSE;
  ExpectRead (Before, sizeof (Before));
  ExpectUpdate (EFI_SECURITY_VIOLATION);
  ExpectRead (Before, sizeof (Before), EFI_SUCCESS, Scenario.ExpectedAfterAttributes);
  CheckResult (EFI_COMPROMISED_DATA, EcitObservationFailure);
}

TEST_F (AuditScenarioTest, RejectsDeletionEvenWhenPostconditionMatches) {
  testing::InSequence  Sequence;

  Scenario.ExpectedStatus    = EFI_SECURITY_VIOLATION;
  Scenario.ExpectedAfter     = NULL;
  Scenario.ExpectedAfterSize = 0;
  Scenario.ExpectMutation    = FALSE;
  ExpectRead (Before, sizeof (Before));
  ExpectUpdate (EFI_SECURITY_VIOLATION);
  ExpectRead (NULL, 0, EFI_NOT_FOUND);
  CheckResult (EFI_COMPROMISED_DATA, EcitObservationFailure);
}

TEST_F (AuditScenarioTest, UnexpectedOperationStatusRecordsFailure) {
  testing::InSequence  Sequence;

  Scenario.ExpectedAfter = Before;
  ExpectRead (Before, sizeof (Before));
  ExpectUpdate (EFI_DEVICE_ERROR);
  ExpectRead (Before, sizeof (Before));
  CheckResult (EFI_COMPROMISED_DATA, EcitObservationFailure);
}

TEST_F (AuditScenarioTest, UnexpectedPostconditionRecordsFailure) {
  testing::InSequence  Sequence;

  ExpectRead (Before, sizeof (Before));
  ExpectUpdate ();
  ExpectRead (Before, sizeof (Before));
  CheckResult (EFI_COMPROMISED_DATA, EcitObservationFailure);
}

TEST_F (AuditScenarioTest, ReadFailureBeforeUpdateRemainsInconclusive) {
  ExpectRead (NULL, 0, EFI_DEVICE_ERROR);
  CheckResult (EFI_DEVICE_ERROR, EcitObservationInconclusive);
}

TEST_F (AuditScenarioTest, ReadFailureAfterUpdateRemainsInconclusive) {
  testing::InSequence  Sequence;

  ExpectRead (Before, sizeof (Before));
  ExpectUpdate ();
  ExpectRead (NULL, 0, EFI_DEVICE_ERROR);
  CheckResult (EFI_DEVICE_ERROR, EcitObservationInconclusive);
}

TEST_F (AuditScenarioTest, RunsWithoutClaimReporting) {
  testing::InSequence  Sequence;

  Scenario.CoveredClaims     = NULL;
  Scenario.CoveredClaimCount = 0;
  ExpectRead (Before, sizeof (Before));
  ExpectUpdate ();
  ExpectRead (After, sizeof (After));
  EXPECT_EQ (ExecuteAuthVariableScenario (&Scenario, NULL, 0), EFI_SUCCESS);
}

int
main (
  int   argc,
  char  *argv[]
  )
{
  testing::InitGoogleTest (&argc, argv);
  return RUN_ALL_TESTS ();
}
