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
    slots = 1
    if batch >= 2:
        slots = max(range(2, min(5, batch)+1), key=lambda n: ((batch//n)*n, -n))
        batch //= slots
    assert slots * batch * max(group,host_slice * (1<<bd)) <= BUDGET
    return tw, th, gx, group, host_slice, groups, batch, slots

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
            for bd in (0, 1, 3, 4):
                align = 3 if bpp == 8 else 2
                # The actual MP4 lighting dimensions plus an odd tail and padded width.
                for w,h,d in ((1664,448,1344),(67,49,19)):
                    tw,th,gx,group,host,groups,batch,slots = geometry(w,h,d,bpp,bh,bd,align)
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
# Actual TIC dimensions: 16-slice GOB groups, width spacing 2.
for bpp, alignment, expected in ((8, 5, 500957184), (16, 4, 1001914368)):
    tw,th,gx,group,host,groups,batch,slots = geometry(1664,448,1344,bpp,1,4,alignment)
    assert host*1344 == expected
    assert group*groups == expected
    assert 0 < batch*host*16 <= BUDGET
    print(f'MP4 {"BC1" if bpp == 8 else "BC6H"}: full={expected} slot={batch*host*16} combined={slots*batch*host*16} groups={groups} batch={batch}')
# Check that the actual source uses a deferred allocation, then waits after the copy.
source = (Path(__file__).resolve().parents[1] / 'Eglantine/src/video_core/texture_cache/texture_cache.h').read_text(encoding='utf-8')
part = source.split('constexpr u64 volume_budget = 64_MiB;',1)[1].split('if (True(image.flags & excluded)',1)[0]
assert 'UploadStagingBuffer(static_cast<size_t>(staging_bytes), true)' in part
assert part.index('image.UploadMemory(*staging, std::span<const BufferImageCopy>{copies.data(), pending});') < part.index('runtime.Finish();')
assert part.index('runtime.Finish();') < part.index('pending = 0;', part.index('runtime.Finish();'))
assert 'if (pending == plan.slots) flush();' in part
assert part.index('if (pending == plan.slots) flush();') < part.index('flush();', part.index('if (pending == plan.slots) flush();') + len('if (pending == plan.slots) flush();')) < part.index('runtime.FreeDeferredStagingBuffer(*staging);')
assert 'staging->mapped_span.subspan(slot_offset, host_bytes)' in part
assert '.buffer_offset = slot_offset' in part
assert part.index('XXH3_128bits(guest.data(), guest_bytes)') < part.index('if (compare && image.volume_batch_hashes[index] == hash)') < part.index('staging.emplace(runtime.UploadStagingBuffer')
assert 'image.volume_hash_tick == image.modification_tick' in part
assert 'image.volume_hash_native == native' in part
assert 'image.aliased_images.empty() && !image.HasScaled()' in part
assert 'ImageFlagBits::GpuModified | ImageFlagBits::Alias' in part
assert source.count('InvalidateVolumeUploadHashes();') >= 5
# Model first upload, identical remap, changed slice, new host image and invalidation.
from hashlib import blake2b

def simulate(batches, previous, eligible=True):
    hashes = [blake2b(b, digest_size=16).digest() for b in batches]
    compare = eligible and previous is not None and len(previous) == len(hashes)
    changed = [i for i, h in enumerate(hashes) if not compare or previous[i] != h]
    return hashes if eligible else None, changed

first = [bytes(4096), bytes([42])*4096, bytes([7])*4096]
hashes, changed = simulate(first, None)
assert changed == [0,1,2]
assert simulate(first, hashes)[1] == []
modified = list(first)
modified[1] = modified[1][:-1] + bytes([43])
updated, changed = simulate(modified, hashes)
assert changed == [1]
assert simulate(modified, updated)[1] == []
assert simulate(modified, None)[1] == [0,1,2]
assert simulate(modified, updated, eligible=False) == (None,[0,1,2])
print('PASS: first upload, identical sparse remap, changed final byte, new image, invalidation and non-cacheable fallback')
assert 'excluded & ~ImageFlagBits::Sparse' in part
assert 'if (!bounded_volume_upload && gpu_unswizzle_enabled' in source
assert all('EDEN_VOLUME_V6_' + event in source for event in ('ROUTE', 'START', 'DONE', 'SKIP'))
print('PASS: BC1/BC6H volume geometry, native/legacy tiling, partial Z groups, 64 MiB staging bound and GPU reuse order')
