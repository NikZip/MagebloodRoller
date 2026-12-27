#pragma once
#include <array>
#include <algorithm>

namespace roller {
using Legacy = std::array<int,4>;
using Reject = std::array<int,3>;
enum Result { Unknown, Keep, Roll };
enum Source { Bag, Stash, Both };
constexpr bool valid(Reject r) {
    std::sort(r.begin(),r.end());
    return r.front()>=0 && r[0]!=r[1] && r[1]!=r[2];
}
constexpr Result decide(const Legacy& values, const Reject& reject) {
    if (!valid(reject) || (std::ranges::min)(values)<0) return Unknown;
    for (int v: values) if (std::ranges::find(reject,v)!=reject.end()) return Roll;
    return Keep;
}
constexpr int source(int mode,int bag,int stash,int spent,int limit) {
    if (limit<0 || (limit && spent>=limit)) return -1;
    if (mode!=Stash && bag>0) return Bag;
    if (mode!=Bag && stash>0) return Stash;
    return -1;
}
constexpr bool confirmed(int before,int after,int count,int now,bool fresh) {
    return fresh && before>0 && after>before && count>0 && now==count-1;
}
}

namespace roller {
static_assert(decide({1,1,1,1},{2,3,4})==Keep);
static_assert(decide({1,2,1,1},{2,3,4})==Roll);
static_assert(decide({3,1,1,1},{2,3,4})==Roll);
static_assert(decide({1,1,1,4},{2,3,4})==Roll);
static_assert(decide({2,3,4,4},{2,3,4})==Roll);
static_assert(decide({1,-1,2,1},{2,3,4})==Unknown);
static_assert(source(Bag,0,1,0,0)==-1 && source(Stash,1,2,0,1)==Stash);
static_assert(source(Both,1,1,1,0)==Bag && source(Both,0,1,1,0)==Stash);
static_assert(source(Both,1,1,2,2)==-1);
static_assert(confirmed(1,2,2,1,true) && !confirmed(1,1,2,1,true));
static_assert(!confirmed(1,2,2,1,false) && !confirmed(1,2,2,2,true));
}
