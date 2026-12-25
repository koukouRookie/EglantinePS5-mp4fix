// SPDX-License-Identifier: GPL-3.0-or-later
#include "../Eglantine/src/video_core/texture_cache/volume_cpu.h"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <random>
#include <thread>
#include <vector>
using namespace VideoCommon::VolumeCpu;

// Reference address for each byte, independent of the four-copy implementation.
static std::size_t Address(const Layout& l, unsigned z, unsigned y, std::size_t x) {
    auto gob = (z >> l.block_depth) * l.z_group +
       (std::size_t{z & ((1U << l.block_depth)-1)} << (9+l.block_height)) +
       (y >> (3+l.block_height))*l.y_band +
       (std::size_t{(y>>3)&((1U<<l.block_height)-1)}<<9) + (x>>6)*l.x_stride;
    auto off = gob + ((x&32)<<3) + ((y&6)<<5) + ((x&16)<<1) + ((y&1)<<4) + (x&15);
    if (l.native) { const auto bit = ((off>>5)^(off>>6))&1; off ^= (bit<<5)|(bit<<6); }
    return off;
}

static Layout Make(unsigned w,unsigned h,unsigned d,unsigned bpp,unsigned bh,unsigned bd,
                   unsigned alignment,bool native) {
    const std::size_t pitch=std::size_t{w}*bpp;
    const auto stride=((std::size_t{w}+(1U<<alignment)-1)>>(alignment))<<alignment;
    const auto guest=((stride*bpp+63)/64)*(std::size_t{512}<<(bh+bd))*
        ((h+(8U<<bh)-1)/(8U<<bh))*((d+(1U<<bd)-1)/(1U<<bd));
    return Layout::Make(w,h,d,bpp,bh,bd,alignment,native,guest,pitch*h*d);
}

int main() {
    std::mt19937 rng(37);
    for (unsigned bpp: {8U,16U})
    for (unsigned bh: {0U,1U,3U})
    for (unsigned bd: {0U,1U,4U})
    for (unsigned h: {7U,16U,19U})
    for (unsigned d: {1U,3U,17U})
    for (bool native: {false,true}) {
        const auto l=Make(24,h,d,bpp,bh,bd,5,native);
        assert(l);
        std::vector<Byte> in(l.guest_bytes);
        for(auto& x:in) x=static_cast<Byte>(rng());
        std::vector<Byte> out(l.host_bytes+64,0xCC);
        auto dst=std::span{out}.subspan(32,l.host_bytes);
        const auto mid=d/2;
        std::thread worker([&]{DecodeSlices(l,dst,in,mid,d);});
        DecodeSlices(l,dst,in,0,mid);
        worker.join();
        for(unsigned z=0;z<d;++z)
            for(unsigned y=0;y<h;++y)
                for(std::size_t x=0;x<l.pitch;++x)
                    assert(dst[z*l.slice+y*l.pitch+x]==in[Address(l,z,y,x)]);
        for(unsigned i=0;i<32;++i) {
            assert(out[i]==0xCC); assert(out[l.host_bytes+32+i]==0xCC);
        }
    }
    assert(!Make(23,16,16,8,1,1,5,true));
    assert(!Layout::Make(24,16,16,8,1,1,5,true,0,0));
    // Full-size representative MP4 group, no additional buffers beyond input/output.
    auto l=Make(416,112,32,16,1,4,4,true);
    assert(l);
    std::vector<Byte> in(l.guest_bytes),out(l.host_bytes),ref(l.host_bytes);
    for(auto& x:in) x=static_cast<Byte>(rng());
    for(unsigned z=0;z<l.depth;++z)
        for(unsigned y=0;y<l.height;++y)
            for(std::size_t x=0;x<l.pitch;++x)
                ref[z*l.slice+y*l.pitch+x]=in[Address(l,z,y,x)];
    DecodeSlices(l,out,in,0,l.depth);
    assert(out==ref);
    std::puts("PASS: native/legacy GOBs, bpp 8/16, padding, Z tails, two disjoint slice ranges, guard bytes, MP4 geometry, rejection");
}
