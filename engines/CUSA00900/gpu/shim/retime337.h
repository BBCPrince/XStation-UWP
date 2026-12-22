/* SPDX-License-Identifier: GPL-2.0-or-later
 * Reduce competition between background disk writes and level streaming
 * only while the app can afford the queued pages. Demand and make-room
 * operations never consult this hint. */
static uint32_t xs_stream_started;
static void xs_stream_offer(uint32_t now,unsigned bytes){
    if(bytes>=16u*1048576u && bytes<=128u*1048576u)
        __atomic_store_n(&xs_stream_started,now,__ATOMIC_RELEASE);
}
static unsigned xs_stream_limit(uint32_t now,int urgent,uint64_t usage,uint64_t limit,
                                uint64_t low,unsigned current){
    if(!current || urgent || !usage || usage<=low || usage>=limit)return current;
    const uint32_t start=__atomic_load_n(&xs_stream_started,__ATOMIC_ACQUIRE);
    if(!start || now-start>=10500u)return current;
    const uint64_t room=limit-usage;
    if(room>=(UINT64_C(896)<<20))return 0;
    if(room>=(UINT64_C(800)<<20) && current>12)return 12;
    return current;
}
