// If prior signals were all registered with the same in-order copy pool,
// we need not wait for them to finish before registering another one.
// A scheduler's completion counter also acts as its lifetime token.
// Retain just the last counter per issuing thread, never the scheduler.
// Caller is the single producer. A recorder submission or a switch
// between producers breaks the sequence, and reverts to the recorder
// until its earlier in-order signals have retired.
namespace Crowd::Retire {
template<class Token> struct Trail {
    Token token{};
    uint64_t next=0;
    bool MayQueue(const Token& owner,uint64_t issued,uint64_t done,
                  uint64_t expected,uint64_t completed)const noexcept {
        if(expected!=completed || done>issued)return false;
        return issued==done || (token==owner && next==issued);
    }
    void Sent(const Token& owner,uint64_t issued) {
        if(token!=owner)token=owner;
        next=issued+1;
    }
};
}
