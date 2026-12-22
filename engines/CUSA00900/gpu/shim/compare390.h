// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
namespace XsCompare {
using U=std::uint64_t;
struct Action {bool compare;bool prior;};
struct Policy {
    U observed=0,saved=0,late=0;
    // Preserve all startup checks and the validation at each 64-call
    // boundary unless the previous block already compared a coherent
    // buffer during a mandatory GPU drain. Never make a writer ready.
    constexpr Action Plan(bool enabled,bool mapped,bool invalid,U last,U tick,
                          U count,U checked) {
        const bool prior=mapped && last && last<tick && !invalid;
        const bool due=prior && (checked<4 || !(count&63));
        if(!enabled || !mapped || invalid || checked<4 || !last || last>tick)
            return {due,prior};
        if(last==tick){
            observed=count+1;
            ++late;
            return {true,false};
        }
        if(due && observed && observed<=count && count-observed<64) {
            ++saved;
            return {false,true};
        }
        return {due,true};
    }
};
}
