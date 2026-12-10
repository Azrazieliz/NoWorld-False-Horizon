"""Source-only regression fixtures for reflection type resolution."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from unreal_reflection_preflight import scan


# Actual failing signature from c37e47781e57220ea9fc18b917fbafd8e9eedd14,
# OGGate12RulerSessionSubsystem.h:122; shortened enclosing declarations only.
SESSION = '''#include "World/OGInventoryStorageService.h"
#include "OGGate12RulerSessionSubsystem.generated.h"
UCLASS()
class UOGGate12RulerSessionSubsystem : public UGameInstanceSubsystem
{
    GENERATED_BODY()
    UFUNCTION(BlueprintCallable,Category="OfflineGame|Ruler|Objects")
    bool ReadOwnedStorage(const FOGEntityId& Item,TArray<FOGInventoryStorageMove>& Out,FString& Error);
};
'''
# Actual unreflected type declaration from the failed source revision.
PLAIN = '''struct OFFLINEGAME_API FOGInventoryStorageMove
{
    FOGEntityId RulerId,ItemId,OwnerId,From,Destination;
    FString FromName,DestinationName,Reason,ConfirmationToken;
    int64 Amount=1;
    bool bCanMove=false;
    TMap<FName,int64> Before,After,Capacity;
};
'''
# Minimal valid reflected equivalent of the corrected type at bdeb0a8.
VALID = '''#include "OGInventoryStorageService.generated.h"
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGInventoryStorageMove
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId RulerId;
    UPROPERTY(BlueprintReadOnly) TMap<FName,int64> Before;
};
'''


def scan_case(body, session=SESSION, extra=None):
    headers = {'Public/Runtime/OGGate12RulerSessionSubsystem.h': session,
               'Public/World/OGInventoryStorageService.h': body}
    headers.update(extra or {})
    return scan(headers)


class ReflectionPreflightTests(unittest.TestCase):
    def test_exact_historical_defect_rejected(self):
        errors, warnings = scan_case(PLAIN, '\n' * 114 + SESSION)
        self.assertEqual(len(errors), 1)
        self.assertIn('FOGInventoryStorageMove has a complete local C++ definition but no reflected declaration', errors[0])
        self.assertIn('OGGate12RulerSessionSubsystem.h:122:', errors[0])
        self.assertEqual(warnings, [])

    def test_corrected_reflected_type_accepted(self):
        self.assertEqual(scan_case(VALID), ([], []))

    def test_non_reflected_property_and_return_rejected(self):
        body = '''UPROPERTY() FOGInventoryStorageMove Value;
UFUNCTION() FOGInventoryStorageMove Result();'''
        errors, _ = scan_case(PLAIN, body)
        self.assertEqual(len(errors), 2)

    def test_comments_strings_and_unreflected_functions_ignored(self):
        self.assertEqual(scan_case(PLAIN, '''// UFUNCTION() FOGInventoryStorageMove Bad();
const char* S = "UPROPERTY() FOGInventoryStorageMove Value";
/* UFUNCTION() FOGInventoryStorageMove Bad(); */
FOGInventoryStorageMove Native();'''), ([], []))

    def test_transitive_includes_resolve(self):
        session = SESSION.replace('World/OGInventoryStorageService.h', 'World/Bridge.h')
        self.assertEqual(scan_case(VALID, session, {'Public/World/Bridge.h': '#include "World/OGInventoryStorageService.h"'}), ([], []))

    def test_missing_include_is_warning(self):
        errors, warnings = scan_case(VALID, SESSION.replace('#include "World/OGInventoryStorageService.h"', ''))
        self.assertEqual(errors, [])
        self.assertEqual(len(warnings), 1)

    def test_nested_container_and_unsupported_pointer(self):
        errors, _ = scan_case(VALID, '''UPROPERTY() TArray<TMap<FName,int64>> Bad;
UPROPERTY() TSharedPtr<FOGInventoryStorageMove> Ptr;''')
        self.assertEqual(len(errors), 2)

    def test_unresolved_engine_types_not_falsely_rejected(self):
        self.assertEqual(scan_case(PLAIN, 'UFUNCTION() FVector Good(const UObject* Input);'), ([], []))

    def test_forward_declaration_does_not_replace_complete_reflection(self):
        self.assertEqual(scan_case(VALID, 'struct FOGInventoryStorageMove;\n' + SESSION), ([], []))

    def test_default_and_uparam_do_not_introduce_fake_types(self):
        self.assertEqual(scan_case(PLAIN, '''UFUNCTION() void Test(UPARAM(ref) int64& Count, FString Arg = TEXT("FOGInventoryStorageMove"));'''), ([], []))


if __name__ == '__main__':
    unittest.main()
