#!/usr/bin/env python3
"""Check BC volume staging Z-group geometry against the full block-linear decoder."""
from pathlib import Path

BUDGET = 64 << 20

def ceil(n, d):
    return (n + d - 1) // d

def geometry(w, h, d, bpp, bh, bd, alignment):
    tw, th = ceil(w, 4), ceil(h, 4)
    stride = ceil(tw, 1 << alignment) * (1 << alignment) * bpp
    gx = ceil(stride, 64)
    bands = ceil(th, 8 << bh)
    group = gx * bands * (512 << (bh + bd))
    host_slice = tw * th * bpp
    groups = ceil(d, 1 << bd)
    batch = min(groups, BUDGET // max(group, host_slice * (1 << bd)))
    return tw, th, gx, group, host_slice, groups, batch

def offset(x, y, z, bh, bd, gx, group, native):
    # x is a byte coordinate. GOB address is the decoder's bit permutation.
    gob = (z >> bd) * group + ((z & ((1 << bd)-1)) << (9+bh))
    gob += (y >> (3+bh)) * (gx << (9+bh+bd))
    gob += ((y >> 3) & ((1 << bh)-1)) << 9
    gob += (x >> 6) << (9+bh+bd)
    within = ((x & 32) << 3) | ((y & 6) << 5) | ((x & 16) << 1) | ((y & 1) << 4) | (x & 15)
    value = gob + within
    if native:
        bit = ((value >> 5) ^ (value >> 6)) & 1
        value ^= (bit << 5) | (bit << 6)
    return value

for bpp in (8, 16):
    for native in (False, True):
        for bh in (0, 1, 3):
            for bd in (0, 1, 3):
                align = 3 if bpp == 8 else 2
                # The actual MP4 lighting dimensions plus an odd tail and padded width.
                for w,h,d in ((1664,448,1344),(67,49,19)):
                    tw,th,gx,group,host,groups,batch = geometry(w,h,d,bpp,bh,bd,align)
                    assert batch > 0
                    assert batch * max(group,host*(1<<bd)) <= BUDGET
                    covered = 0
                    for g in range(0,groups,batch):
                        count=min(batch,groups-g)
                        z=g*(1<<bd)
                        depth=min(count*(1<<bd),d-z)
                        assert z == covered
                        covered += depth
                        for dz in {0, depth-1}:
                            for y in {0,th-1,min(th-1,8)}:
                                for x in {0,tw*bpp-1,min(64,tw*bpp-1)}:
                                    local=offset(x,y,dz,bh,bd,gx,group,native)
                                    full=offset(x,y,z+dz,bh,bd,gx,group,native)
                                    assert local+g*group == full
                                    assert local < count*group
                    assert covered == d
# Check that the actual source uses a deferred allocation, then waits after the copy.
source = (Path(__file__).resolve().parents[1] / 'Eglantine/src/video_core/texture_cache/texture_cache.h').read_text(encoding='utf-8')
part = source.split('constexpr u64 volume_budget = 64_MiB;',1)[1].split('if (True(image.flags & excluded)',1)[0]
assert 'UploadStagingBuffer(static_cast<size_t>(staging_bytes), true)' in part
assert part.index('image.UploadMemory(staging, copies);') < part.index('runtime.Finish();')
assert part.index('image.UploadMemory(staging, copies);') < part.index('runtime.FreeDeferredStagingBuffer(staging);')
print('PASS: BC1/BC6H volume geometry, native/legacy tiling, partial Z groups, 64 MiB staging bound and GPU reuse order')

