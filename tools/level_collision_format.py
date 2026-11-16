"""ALC1 v1 offline validation. No revision or pack-wide identity dependency."""
import hashlib
import struct
from pathlib import Path
from collision_cook_format import cache_hash


def parse_level_cache(path, package_dir=None, coalesced=None):
    data = Path(path).read_bytes()
    if len(data) < 160 or data[:4] != b'ALC1':
        raise ValueError('not an ALC1 level cache')
    version, total, nk, nv, nt, ng, nn = struct.unpack_from('<7I', data, 4)
    if (version != 1 or total != len(data) or total > 256*1024*1024 or
            not nk or nk % 8 or 160+nk+nv*12+nt*20+nn*32+ng*20 != total):
        raise ValueError('ALC1 header/length')
    if cache_hash(data[:128]+data[136:]) != struct.unpack_from('<Q', data, 128)[0]:
        raise ValueError('ALC1 payload hash')
    key = data[160:160+nk]
    at = 0

    def text():
        nonlocal at
        n, = struct.unpack_from('<I', key, at)
        at += 4
        if at+n > len(key):
            raise ValueError('ALC1 key text length')
        value = key[at:at+n].decode('utf-8')
        at += n
        return value

    def source():
        nonlocal at
        n, = struct.unpack_from('<Q', key, at)
        digest = key[at+8:at+40]
        if len(digest) != 32:
            raise ValueError('ALC1 source length')
        at += 40
        return n, digest.hex()

    def verify(blob, identity, label):
        if (len(blob), hashlib.sha256(blob).hexdigest()) != identity:
            raise ValueError('ALC1 source mismatch: '+label)

    try:
        algorithm, level = text(), text()
        if algorithm != 'level-collision-1':
            raise ValueError('ALC1 algorithm version')
        if not level or any(c in level for c in ('/', '\\', ':', '..')):
            raise ValueError('ALC1 unsafe level')
        config = source()
        if coalesced is not None:
            verify(Path(coalesced).read_bytes(), config, 'config')
        count, = struct.unpack_from('<I', key, at)
        at += 4
        sources = []
        for _ in range(count):
            name, identity = text(), source()
            if not name or any(c in name for c in ('/', '\\', ':', '..')):
                raise ValueError('ALC1 unsafe package')
            if package_dir is not None:
                verify((Path(package_dir)/(name+'.upk')).read_bytes(), identity, name)
            sources.append(dict(name=name, size=identity[0], sha256=identity[1]))
        if [s['name'] for s in sources] != sorted(set(s['name'] for s in sources)):
            raise ValueError('ALC1 source ordering')
        if level not in [s['name'] for s in sources]:
            raise ValueError('ALC1 level source missing')
    except (struct.error, UnicodeError) as exc:
        raise ValueError('ALC1 malformed identity') from exc
    digest = hashlib.sha256(key).hexdigest()
    if Path(path).name != level+'-'+digest+'.alc':
        raise ValueError('ALC1 content filename mismatch')
    return dict(format='ALC1', version=version, algorithm=algorithm, level=level,
                key_sha256=digest, bytes=total, triangles=nt, vertices=nv,
                groups=ng, bvh_nodes=nn, sources=sources,
                config_size=config[0], config_sha256=config[1])
