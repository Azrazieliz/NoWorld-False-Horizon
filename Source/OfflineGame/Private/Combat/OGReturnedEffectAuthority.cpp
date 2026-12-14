#include "Combat/OGReturnedEffectAuthority.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

namespace
{
bool SameReturnField(const FJsonObject& Row,const TCHAR* Key,const FString& Expected)
{
    FString Value;
    return Row.HasTypedField<EJson::String>(Key) && Row.TryGetStringField(Key,Value) &&
        Value.Equals(Expected,ESearchCase::CaseSensitive);
}
}

void FOGWorldProjectileOwnershipTransfer::WriteTo(FJsonObject& Out) const
{
    Out.SetStringField(TEXT("prior_owner"),PriorOwner.ToString());
    Out.SetStringField(TEXT("new_owner"),NewOwner.ToString());
    Out.SetStringField(TEXT("field_definition"),FieldDefinition.ToString());
    Out.SetStringField(TEXT("field_instance"),FieldInstance.ToString());
    Out.SetStringField(TEXT("field_action"),FieldAction.ToString());
    Out.SetStringField(TEXT("sequence"),LexToString(Sequence));
    Out.SetStringField(TEXT("observation"),LexToString(Observation));
}

bool FOGWorldProjectileOwnershipTransfer::Matches(const FJsonObject& Row) const
{
    return SameReturnField(Row,TEXT("prior_owner"),PriorOwner.ToString()) &&
        SameReturnField(Row,TEXT("new_owner"),NewOwner.ToString()) &&
        SameReturnField(Row,TEXT("field_definition"),FieldDefinition.ToString()) &&
        SameReturnField(Row,TEXT("field_instance"),FieldInstance.ToString()) &&
        SameReturnField(Row,TEXT("field_action"),FieldAction.ToString()) &&
        SameReturnField(Row,TEXT("sequence"),LexToString(Sequence)) &&
        SameReturnField(Row,TEXT("observation"),LexToString(Observation));
}

void FOGReturnedEffectAuthority::WriteTo(FJsonObject& Out,bool bFullChain) const
{
    if (Transfers.IsEmpty()) return;
    auto Evidence=MakeShared<FJsonObject>();
    Evidence->SetStringField(TEXT("original_payer"),OriginalPayer.ToString());
    Evidence->SetStringField(TEXT("original_action"),OriginalAction.ToString());
    Evidence->SetStringField(TEXT("delivery_id"),Delivery.ToString());
    Evidence->SetStringField(TEXT("step"),LexToString(StepIndex));
    Evidence->SetStringField(TEXT("delivery"),LexToString(DeliveryIndex));
    Evidence->SetStringField(TEXT("operation"),LexToString(OperationIndex));
    Evidence->SetStringField(TEXT("launch_sequence"),LexToString(LaunchSequence));
    Evidence->SetStringField(TEXT("application_sequence"),LexToString(ApplicationSequence));
    Evidence->SetStringField(TEXT("controller"),Transfers.Last().NewOwner.ToString());
    Evidence->SetStringField(TEXT("transfer_sequence"),LexToString(Transfers.Last().Sequence));
    if (bFullChain)
    {
        TArray<TSharedPtr<FJsonValue>> Rows;
        for (const auto& Transfer:Transfers)
        {
            auto Row=MakeShared<FJsonObject>();
            Transfer.WriteTo(*Row);
            Rows.Add(MakeShared<FJsonValueObject>(Row));
        }
        Evidence->SetArrayField(TEXT("ownership_transfers"),MoveTemp(Rows));
    }
    Out.SetObjectField(TEXT("returned_application"),Evidence);
}

bool FOGReturnedEffectAuthority::MatchesChain(const FJsonObject& Evidence) const
{
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (Transfers.IsEmpty() || !Evidence.TryGetArrayField(TEXT("ownership_transfers"),Rows) ||
        !Rows || Rows->Num()!=Transfers.Num()) return false;
    for (int32 Index=0;Index<Transfers.Num();++Index)
    {
        const auto& Value=(*Rows)[Index];
        const TSharedPtr<FJsonObject>* Row=nullptr;
        if (!Value || !Value->TryGetObject(Row) || !Row || !Row->IsValid() || !Transfers[Index].Matches(**Row)) return false;
    }
    return true;
}

bool FOGReturnedEffectAuthority::Matches(const FJsonObject& Application) const
{
    if (!IsSet()) return !Application.HasField(TEXT("returned_application"));
    const TSharedPtr<FJsonObject>* Evidence=nullptr;
    double Index=-1;
    if (Transfers.IsEmpty() || !Application.TryGetObjectField(TEXT("returned_application"),Evidence) ||
        !Evidence || !Evidence->IsValid() || !SameReturnField(Application,TEXT("application_action_id"),OriginalAction.ToString()) ||
        !Application.TryGetNumberField(TEXT("operation_index"),Index) || Index!=OperationIndex) return false;
    const auto& Row=**Evidence;
    return SameReturnField(Row,TEXT("original_payer"),OriginalPayer.ToString()) &&
        SameReturnField(Row,TEXT("original_action"),OriginalAction.ToString()) &&
        SameReturnField(Row,TEXT("delivery_id"),Delivery.ToString()) &&
        SameReturnField(Row,TEXT("step"),LexToString(StepIndex)) &&
        SameReturnField(Row,TEXT("delivery"),LexToString(DeliveryIndex)) &&
        SameReturnField(Row,TEXT("operation"),LexToString(OperationIndex)) &&
        SameReturnField(Row,TEXT("launch_sequence"),LexToString(LaunchSequence)) &&
        SameReturnField(Row,TEXT("application_sequence"),LexToString(ApplicationSequence)) &&
        SameReturnField(Row,TEXT("controller"),Transfers.Last().NewOwner.ToString()) &&
        SameReturnField(Row,TEXT("transfer_sequence"),LexToString(Transfers.Last().Sequence)) &&
        MatchesChain(Row);
}
