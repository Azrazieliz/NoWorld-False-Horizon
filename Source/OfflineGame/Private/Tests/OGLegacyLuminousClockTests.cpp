#if WITH_DEV_AUTOMATION_TESTS
#include "../Combat/OGLegacyLuminousCombatState.h"
#include "Misc/AutomationTest.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGLuminousClockMigrationTest,
    "OfflineGame.Combat.Mechanisms.SpecializedOwnerClockMigration",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGLuminousClockMigrationTest::RunTest(const FString& Parameters)
{
    const FOGEntityId Base=FOGEntityId::NewId(), Alter=FOGEntityId::NewId(), Target=FOGEntityId::NewId();
    auto RoundTrip=[&](FOGLegacyLuminousCombatState& Before,int32 Version,FOGLegacyLuminousCombatState& After)
    {
        FString Error; TArray<uint8> Bytes;
        FMemoryWriter Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Writer(Memory,false);
        if (!Before.SerializeCheckpoint(Writer,Version,Error) || Writer.IsError()) { AddError(Error); return false; }
        FMemoryReader Input(Bytes,true); FObjectAndNameAsStringProxyArchive Reader(Input,false);
        if (!After.SerializeCheckpoint(Reader,Version,Error) || Reader.IsError() || Input.Tell()!=Input.TotalSize())
        { AddError(Error); return false; }
        return true;
    };
    FOGLegacyLuminousCombatState Old, Migrated;
    auto& B=Old.LuminousBaseStates.FindOrAdd(Base);
    B.OwnerActions=MAX_int32-3; B.NextA2ReadyOwnerAction=MAX_int32;
    B.LastBleedReserveOwnerAction=-1; B.HemalMarkExpiryOwnerAction.Add(Target,MAX_int32);
    auto& A=Old.LuminousAlterStates.FindOrAdd(Alter);
    A.OwnerActions=MAX_int32-1; A.MartyrStanceExpires=-1; A.WoundExpiryOwnerAction.Add(Target,MAX_int32);
    auto& Field=Old.LuminousFields.FindOrAdd(Base);
    Field.ActivatedOwnerAction=MAX_int32-3; Field.ExpiresBeforeOwnerAction=MAX_int32;
    if (!TestTrue(TEXT("Historical int32 state decodes into exact new fields"),RoundTrip(Old,1,Migrated))) return false;
    const auto& MB=Migrated.LuminousBaseStates.FindChecked(Base);
    TestEqual(TEXT("Historical own-action counter"),MB.OwnerActions,int64(MAX_int32-3));
    TestTrue(TEXT("Historical cooldown and mark deadlines"),
        MB.NextA2ReadyOwnerAction>=MAX_int32 && MB.NextA2ReadyOwnerAction<=MAX_int32 &&
        MB.HemalMarkExpiryOwnerAction.FindChecked(Target)>=MAX_int32);
    TestEqual(TEXT("Historical -1 action stamp"),MB.LastBleedReserveOwnerAction,int64(-1));
    TestTrue(TEXT("Historical negative expiry sentinel"),
        Migrated.LuminousAlterStates.FindChecked(Alter).MartyrStanceExpires<0);
    auto& WideBase=Migrated.LuminousBaseStates.FindChecked(Base);
    WideBase.OwnerActions=MAX_int64; WideBase.NextA2ReadyOwnerAction=FOGOwnerActionDeadline::After(MAX_int64,3);
    WideBase.HemalMarkExpiryOwnerAction.FindChecked(Target)=FOGOwnerActionDeadline::After(MAX_int64,2);
    auto& WideAlter=Migrated.LuminousAlterStates.FindChecked(Alter);
    WideAlter.OwnerActions=int64(MAX_int32)+10; WideAlter.WoundExpiryOwnerAction.FindChecked(Target)=FOGOwnerActionDeadline::After(WideAlter.OwnerActions,2);
    FOGLegacyLuminousCombatState Restored;
    if (!TestTrue(TEXT("Wide state round-trips through revision 2"),RoundTrip(Migrated,2,Restored))) return false;
    const auto& RB=Restored.LuminousBaseStates.FindChecked(Base);
    TestEqual(TEXT("Full-width action count survives checkpoint"),RB.OwnerActions,int64(MAX_int64));
    TestTrue(TEXT("Future cooldown does not spuriously unlock at last representable action"),RB.NextA2ReadyOwnerAction>MAX_int64);
    TestTrue(TEXT("Future inclusive expiry remains exact"),RB.HemalMarkExpiryOwnerAction.FindChecked(Target)>MAX_int64);
    TestEqual(TEXT("Alter count no longer wraps at int32"),Restored.LuminousAlterStates.FindChecked(Alter).OwnerActions,int64(MAX_int32)+10);
    FString Error; TArray<uint8> Bytes; FMemoryWriter Memory(Bytes,true);
    FObjectAndNameAsStringProxyArchive Writer(Memory,false);
    TestFalse(TEXT("New wide state cannot be silently truncated to obsolete encoding"),Migrated.SerializeCheckpoint(Writer,1,Error));
    return true;
}
#endif
