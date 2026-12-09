#include "Combat/OGNativeCombatMechanism.h"

namespace
{
TMap<FOGContentId,FOGNativeCombatMechanism>& Mechanisms()
{
    static TMap<FOGContentId,FOGNativeCombatMechanism> Registered;
    return Registered;
}
}
bool FOGNativeCombatMechanisms::Register(FOGNativeCombatMechanism M)
{
    if (!M.Identity.IsValid() || !M.Version.IsValid() || M.AuthorityId.IsNone() ||
        !M.ValidateKit || !M.SupportsAction || !M.Preflight || !M.Execute ||
        Mechanisms().Contains(M.Version)) return false;
    const auto Key=M.Version;
    Mechanisms().Add(Key,MoveTemp(M));
    return true;
}
bool FOGNativeCombatMechanisms::Unregister(const FOGContentId& Identity,const FOGContentId& Version)
{
    const auto* M=Mechanisms().Find(Version);
    return M && M->Identity==Identity && Mechanisms().Remove(Version)==1;
}
const FOGNativeCombatMechanism* FOGNativeCombatMechanisms::Find(const FOGContentId& Identity,const FOGContentId& Version)
{
    const auto* M=Mechanisms().Find(Version);
    return M && M->Identity==Identity ? M : nullptr;
}
bool FOGNativeCombatMechanisms::MatchesKit(const FOGResolvedSkillSet& A,const FOGResolvedSkillSet& B)
{
    if (A.CurrentForm!=B.CurrentForm || A.ActiveSkills.Num()!=B.ActiveSkills.Num() ||
        A.PassiveSkills.Num()!=B.PassiveSkills.Num() || !A.HasSameUltimates(B) ||
        A.HasDuplicateSkills() || B.HasDuplicateSkills()) return false;
    for (const auto& Skill:B.ActiveSkills) if (!A.ActiveSkills.Contains(Skill)) return false;
    for (const auto& Skill:B.PassiveSkills) if (!A.PassiveSkills.Contains(Skill)) return false;
    return true;
}
