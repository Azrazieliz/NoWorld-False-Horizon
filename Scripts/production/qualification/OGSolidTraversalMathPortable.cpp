#include "OGSolidTraversalMath.h"
#include <cassert>
#include <iostream>
using namespace OGSolidTraversalMath;
static void eq(double a,double b){assert(std::abs(a-b)<1e-9);}
int main(){
 double n,f;
 assert(Chord({-10,0,0},{1,0,0},{0,0,0},10,n,f)); eq(n,0);eq(f,20);
 assert(Chord({-12,0,0},{1,0,0},{0,0,0},12,n,f));eq(n,0);eq(f,24);
 assert(Chord({-5,0,0},{1,0,0},{5,7,9},0,n,f));eq(n,0);eq(f,10);
 assert(Chord({-7,0,0},{1,0,0},{5,7,9},2,n,f));eq(n,0);eq(f,14);
 assert(Chord({0,0,-12},{0,0,1},{0,0,7},5,n,f));eq(n,0);eq(f,24);
 assert(Chord({-5,0,3},{1,0,0},{0,0,7},5,n,f));eq(n,0);eq(f,10);
 assert(Chord({-3,0,11},{1,0,0},{0,0,7},5,n,f));eq(n,0);eq(f,6);
 assert(Chord({-4,3,0},{1,0,0},{0,0,0},5,n,f));eq(n,0);eq(f,8);
 assert(Chord({-6,8,0},{1,0,0},{5,7,9},2,n,f));eq(n,1-std::sqrt(3.0));eq(f,11+std::sqrt(3.0));
 assert(!Chord({-10,5,0},{1,0,0},{0,0,0},5,n,f));
 assert(!Chord({-10,7,0},{1,0,0},{5,7,9},0,n,f));
 assert(!Chord({-10,9,0},{1,0,0},{5,7,9},2,n,f));
 assert(!Chord({-10,0,0},{0,0,0},{0,0,0},5,n,f));
 assert(!Chord({-10,0,0},{1,0,0},{0,-1,0},5,n,f));
 std::cout << "14 portable analytic shape/chord cases passed\n";
}
