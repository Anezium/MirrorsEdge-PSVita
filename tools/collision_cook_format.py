"""ACC1 pack preflight. Hashes are two seeded XXH32 lanes, not signatures."""
import struct
from pathlib import Path

MASK = 0xffffffff
P1, P2, P3, P4, P5 = 2654435761, 2246822519, 3266489917, 668265263, 374761393

def _rot(x, n):
    x &= MASK
    return ((x << n) | (x >> (32-n))) & MASK

def xxh32(data, seed=0):
    n = len(data)
    at = 0
    if n >= 16:
        a, b, c, d = (seed+P1+P2)&MASK, (seed+P2)&MASK, seed, (seed-P1)&MASK
        while at+16 <= n:
            x, y, z, w = struct.unpack_from('<4I', data, at)
            a = (_rot(a+x*P2, 13)*P1)&MASK
            b = (_rot(b+y*P2, 13)*P1)&MASK
            c = (_rot(c+z*P2, 13)*P1)&MASK
            d = (_rot(d+w*P2, 13)*P1)&MASK
            at += 16
        h = (_rot(a, 1)+_rot(b, 7)+_rot(c, 12)+_rot(d, 18))&MASK
    else:
        h = (seed+P5)&MASK
    h = (h+n)&MASK
    while at+4 <= n:
        h = (_rot(h+struct.unpack_from('<I', data, at)[0]*P3, 17)*P4)&MASK
        at += 4
    for x in data[at:]:
        h = (_rot(h+x*P5, 11)*P1)&MASK
    h ^= h >> 15
    h = (h*P2)&MASK
    h ^= h >> 13
    h = (h*P3)&MASK
    return h ^ (h >> 16)

def cache_hash(data):
    return xxh32(data) | (xxh32(data, 0x9e3779b1) << 32)

def parse_acc(path, package_dir=None, coalesced=None):
    data = Path(path).read_bytes()
    if len(data)<144 or data[:4]!=b'ACC1':
        raise ValueError('not an ACC1 collision world')
    version, header, size, nk, nv, nt, ng, nn, ns = struct.unpack_from('<9I', data, 4)
    if version!=1 or header!=144 or size!=len(data) or size>0x7fffffff:
        raise ValueError('ACC1 header/version/length')
    if nk%4 or not nk or header+nk+nv*12+nt*20+nn*32+ng*20+ns!=size:
        raise ValueError('ACC1 section lengths')
    if cache_hash(data[:128]+data[136:])!=struct.unpack_from('<Q', data, 128)[0]:
        raise ValueError('ACC1 payload hash mismatch')
    key = memoryview(data)[144:144+nk]
    at = 0
    def u32():
        nonlocal at
        n = struct.unpack_from('<I', key, at)[0]
        at += 4
        return n
    def text():
        nonlocal at
        n = u32()
        if at+n>len(key):
            raise ValueError('ACC1 key text length')
        s = bytes(key[at:at+n]).decode('utf-8')
        at += n
        return s
    try:
        revision = text()
        if len(revision)!=64 or any(c not in '0123456789abcdef' for c in revision):
            raise ValueError('ACC1 converter revision')
        levels = [text() for _ in range(u32())]
        sources = []
        for _ in range(u32()):
            name = text()
            if not name or '/' in name or '\\' in name or ':' in name or '..' in name:
                raise ValueError('ACC1 unsafe source name')
            source_size, source_hash = struct.unpack_from('<QQ', key, at)
            at += 16
            if package_dir is not None:
                source = (Path(package_dir)/(name+'.upk')).read_bytes()
                if len(source)!=source_size or cache_hash(source)!=source_hash:
                    raise ValueError('ACC1 source mismatch: '+name)
            sources.append({'name': name, 'size': source_size, 'hash': '%016x'%source_hash})
        cfg_size, cfg_hash = struct.unpack_from('<QQ', key, at)
        if coalesced is not None:
            config = Path(coalesced).read_bytes() if cfg_size else b''
            if len(config)!=cfg_size or (cache_hash(config) if cfg_size else 0)!=cfg_hash:
                raise ValueError('ACC1 config mismatch')
    except (struct.error, UnicodeError, IndexError) as e:
        raise ValueError('malformed ACC1 key') from e
    return {'magic': 'ACC1', 'version': version, 'converter_revision': revision,
            'vertices': nv, 'triangles': nt, 'groups': ng, 'bvh_nodes': nn,
            'levels': levels, 'sources': sources, 'key_bytes': nk,
            'config_size': cfg_size, 'config_hash': '%016x'%cfg_hash}
