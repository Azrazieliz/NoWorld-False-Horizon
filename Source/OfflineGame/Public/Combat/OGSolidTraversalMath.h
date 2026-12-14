#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

// A line intersected with the Minkowski sum of a box and a sphere. A point
// core represents a sphere, a segment core a capsule, and a 3-D core a box.
// This header deliberately has no engine or gameplay dependency: the native
// custodian and portable geometry qualification execute the same arithmetic.
namespace OGSolidTraversalMath
{
using V3 = std::array<double,3>;

inline bool Chord(const V3& P,const V3& D,const V3& Core,double Round,double& Near,double& Far)
{
    Near=Far=0;
    if (!std::isfinite(Round) || Round<0) return false;
    double DirectionSquared=0;
    for (int I=0;I<3;++I)
    {
        if (!std::isfinite(P[I]) || !std::isfinite(D[I]) || !std::isfinite(Core[I]) || Core[I]<0) return false;
        DirectionSquared+=D[I]*D[I];
    }
    if (!std::isfinite(DirectionSquared) || std::abs(DirectionSquared-1)>1e-6) return false;
    const double Limit=std::numeric_limits<double>::infinity();
    if (Round==0)
    {
        double A=-Limit,B=Limit;
        for (int I=0;I<3;++I)
        {
            if (Core[I]<=0) return false;
            if (D[I]==0)
            {
                if (std::abs(P[I])>=Core[I]) return false;
                continue;
            }
            const double T0=(-Core[I]-P[I])/D[I], T1=(Core[I]-P[I])/D[I];
            A=std::max(A,std::min(T0,T1)); B=std::min(B,std::max(T0,T1));
        }
        if (!std::isfinite(A) || !std::isfinite(B) || !(B>A)) return false;
        Near=A; Far=B; return true;
    }
    // Finite enclosing sphere bounds the line intersection. Each core-face
    // crossing changes the nearest-point formula only on that axis. On an
    // interval between crossings the squared distance is a quadratic.
    const double Bound=std::hypot(P[0],P[1],P[2])+std::hypot(Core[0],Core[1],Core[2])+Round;
    const double R2=Round*Round;
    if (!std::isfinite(Bound) || !std::isfinite(R2) || Bound<=0 || R2<=0) return false;
    std::array<double,8> Cuts{}; int Count=0;
    Cuts[Count++]=-Bound; Cuts[Count++]=Bound;
    for (int I=0;I<3;++I)
        if (D[I]!=0)
            for (double Face:{-Core[I],Core[I]})
            {
                const double T=(Face-P[I])/D[I];
                if (T>-Bound && T<Bound) Cuts[Count++]=T;
            }
    for (int I=1;I<Count;++I)
    {
        const double Key=Cuts[I]; int J=I;
        while (J>0 && Cuts[J-1]>Key) { Cuts[J]=Cuts[J-1]; --J; }
        Cuts[J]=Key;
    }
    bool Interior=false;
    double First=Limit,Last=-Limit;
    for (int J=0;J<Count-1;++J)
    {
        const double L=Cuts[J],H=Cuts[J+1];
        if (!(H>L)) continue;
        const double Mid=L+(H-L)*0.5;
        if (!std::isfinite(Mid)) return false;
        double A=0,B=0,C=-R2;
        for (int I=0;I<3;++I)
        {
            const double X=P[I]+D[I]*Mid;
            if (!std::isfinite(X)) return false;
            const double Offset=X-std::clamp(X,-Core[I],Core[I]);
            if (Offset==0) continue;
            A+=D[I]*D[I]; B+=Offset*D[I]; C+=Offset*Offset;
        }
        if (!std::isfinite(A) || !std::isfinite(B) || !std::isfinite(C)) return false;
        double Entry=L,Exit=H;
        if (A==0)
        {
            if (!(C<0)) continue; // a boundary-parallel tangent is not passage
        }
        else
        {
            const double Discriminant=B*B-A*C;
            if (!std::isfinite(Discriminant)) return false;
            if (!(Discriminant>0)) continue;
            const double Q=-B-std::copysign(std::sqrt(Discriminant),B);
            if (Q==0 || !std::isfinite(Q)) return false;
            const double U=Q/A,V=C/Q;
            Entry=std::max(L,Mid+std::min(U,V)); Exit=std::min(H,Mid+std::max(U,V));
        }
        if (!(Exit>Entry)) continue;
        Interior=true; First=std::min(First,Entry); Last=std::max(Last,Exit);
    }
    if (!Interior || !std::isfinite(First) || !std::isfinite(Last) || !(Last>First)) return false;
    Near=First; Far=Last; return true;
}
}
