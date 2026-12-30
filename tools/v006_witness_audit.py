"""Audit host reads against expanded ME v536/43 + AMB1, or verify a sealed RC2 MPK1.

Build with -DME_READ_WITNESS=ON and set ME_READ_WITNESS to a fresh TSV file.
Use 'trace ROOT TRACE --out PREFIX' for an exhaustive split ledger. Exit 1 means
a tail was touched, 2 means invalid evidence. 'verify ROOT MPK SHA256' requires
the trusted archive digest (including padding) and the exact pre-pack tree.
All export indices are zero-based. Install lz4 for faster block verification.
"""
import argparse
from bisect import bisect_right
from collections import Counter
from contextlib import contextmanager, ExitStack
import csv
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import struct
import sys
import tempfile
import zlib

try:
    import lz4.block as lz4
except ImportError:
    lz4 = None


def require(ok, message):
    if not ok:
        raise ValueError(message)


def decode(block, expected):
    require(0 < len(block) <= expected <= 65536, "bad block size")
    if len(block) == expected:
        return block
    if lz4:
        try:
            result = lz4.decompress(block, uncompressed_size=expected)
            require(len(result) == expected, "short LZ4 block")
            return result
        except lz4.LZ4BlockError:
            pass  # The AMB writer permits a final empty literal run.
    pos, out = 0, bytearray()

    def length(n):
        nonlocal pos
        if n == 15:
            while True:
                require(pos < len(block), "short extension")
                b = block[pos]
                pos += 1
                n += b
                if b < 255:
                    break
        return n

    while pos < len(block):
        token = block[pos]
        pos += 1
        n = length(token >> 4)
        require(pos+n <= len(block) and len(out)+n <= expected, "literal overflow")
        out.extend(block[pos:pos+n])
        pos += n
        if pos == len(block):
            require((token & 15) == 0, "trailing match nibble")
            break
        require(pos+2 <= len(block), "short match")
        distance = int.from_bytes(block[pos:pos+2], "little")
        pos += 2
        n = 4 + length(token & 15)
        require(0 < distance <= len(out) and len(out)+n <= expected, "invalid match")
        run = out[-distance:][:n]
        out.extend((run * ((n+distance-1)//distance))[:n])
    require(len(out) == expected, "decoded length")
    return bytes(out)


def prefixes(path, data, exports):
    blob = path.with_suffix(".amb").read_bytes()
    require(len(blob) >= 236 and blob[:4] == b"AMB1" and
            struct.unpack_from("<I", blob, 4)[0] in (2, 3), "AMB header")
    count, index, sections, blocks, header, size, source, crc, check = struct.unpack_from("<6IQII", blob, 136)
    require((count, sections, source, crc) == (len(exports), 3, len(data), zlib.crc32(data)),
            f"{path}: AMB source mismatch")
    require(header == 236+12*blocks <= size == len(blob) and
            zlib.crc32(blob[:172]+bytes(4)+blob[176:header]) == check, "AMB directory CRC/length")
    pos, i, streams = header, 0, []
    for section in range(3):
        length, n, stored, first, offset = struct.unpack_from("<5I", blob, 176+20*section)
        require(length <= 64 << 20 and n == (length+65535)//65536 and first == i and
                offset == pos and i+n <= blocks and pos+stored <= size, "AMB section")
        stream = bytearray()
        for _ in range(n):
            raw, packed, checksum = struct.unpack_from("<3I", blob, 236+12*i)
            block = blob[pos:pos+packed]
            require(len(block) == packed and zlib.crc32(block) == checksum, "AMB block CRC")
            stream.extend(decode(block, raw))
            pos += packed
            i += 1
        require(len(stream) == length and pos == offset+stored, "AMB section size")
        streams.append(stream)
    require(pos == size and i == blocks and index < len(streams[0]), "AMB index size")
    at, consumed = len(streams[0])-index, [0, 0, 0]
    for _, _, start, size in exports:
        value = 0
        for shift in range(0, 35, 7):
            require(at < len(streams[0]), "short AMB index")
            byte = streams[0][at]
            at += 1
            value |= (byte & 127) << shift
            if byte < 128:
                require(not shift or byte, "noncanonical AMB index")
                break
        else:
            raise ValueError("AMB varint overflow")
        length = size if value == 1 else max(0, value-1)
        require(length <= size, "AMB prefix outside export")
        section = 1 if value == 1 else 2
        off = consumed[section]
        require(streams[section][off:off+length] == data[start:start+length], "AMB body differs")
        consumed[section] += length
        yield length
    require(at == len(streams[0]) and all(consumed[k] == len(streams[k]) for k in (1, 2)),
            "AMB trailing bytes")


def tables(data):
    def i32(at):
        require(0 <= at <= len(data)-4, "truncated package")
        return struct.unpack_from("<i", data, at)[0]

    def string(at):
        n = i32(at)
        width = 2 if n < 0 else 1
        end = at + 4 + abs(n)*width
        require(end <= len(data) and (not n or data[end-width:end] == bytes(width)), "FString")
        text = data[at+4:end-width].decode("utf-16le" if n < 0 else "latin1") if n else ""
        return text, end

    require(data[:8] == struct.pack("<II", 0x9E2A83C1, 536 | (43 << 16)), "expected ME v536/43")
    _, at = string(12)
    names, np, count, ep, imports, ip, depends = struct.unpack_from("<7i", data, at+4)
    require(0 <= names and 0 <= count and 0 <= imports and at+32 <= np <= ip <= ep <= depends <= len(data)
            and ip+28*imports <= ep and ep+72*count <= depends, "invalid table layout")
    strings = []
    for _ in range(names):
        text, np = string(np)
        strings.append(text)
        np += 8
        require(np <= ip, "name map overlap")

    def name(pos):
        key = i32(pos)
        require(0 <= key < names, "name out of range")
        return strings[key]

    imported = [name(ip+i*28+20) for i in range(imports)]
    exports = []
    for _ in range(count):
        ref, size, start, components = i32(ep), i32(ep+32), i32(ep+36), i32(ep+40)
        require(-imports <= ref <= count and components >= 0 and size >= 0 and
                0 <= start <= len(data)-size and (not size or start >= depends), "bad export")
        exports.append((ref, name(ep+12), start, size))
        ep += 44 + 12*components
        generations = i32(ep+4)
        require(0 <= generations <= 4096, "bad generation count")
        ep += 28 + 4*generations
    require(ep == depends, "DependsOffset mismatch")
    return [(imported[-ref-1] if ref < 0 else exports[ref-1][1] if ref else "Class", obj, start, size)
            for ref, obj, start, size in exports]


@dataclass(frozen=True)
class Span:
    offset: int
    size: int
    kind: str
    index: int
    cls: str


# Mirror tools/upk_stripper.h. A whole AMB body has no candidate suffix.
FULL = {"Level", "Model", "Polys", "SkeletalMesh", "AnimSequence", "FaceFXAsset", "FaceFXAnimSet"}
TAIL = "candidate_omitted_tail"


class Package:
    def __init__(self, path):
        data = path.read_bytes()
        exports = tables(data)
        lengths = list(prefixes(path, data, exports))
        self.size = len(data)
        self.sha256 = hashlib.sha256(data).hexdigest()
        self.spans = []
        end = 0
        for i, (cls, _, start, size) in sorted(enumerate(exports), key=lambda row: row[1][2]):
            if not size:
                continue
            require(start >= end, "overlapping exports")
            if start > end:
                self.spans.append(Span(end, start-end, "header_or_tables", -1, "-"))
            prefix = lengths[i]
            keep = size if cls in FULL else min(size, prefix + (24 if cls == "StaticMesh" else 0))
            for a, b, kind in ((0, prefix, "amb_covered"), (prefix, keep, "retained_native"), (keep, size, TAIL)):
                if b > a:
                    self.spans.append(Span(start+a, b-a, kind, i, cls))
            end = start+size
        if end < self.size:
            self.spans.append(Span(end, self.size-end, "header_or_tables", -1, "-"))
        self.starts = [s.offset for s in self.spans]

    def split(self, offset, size):
        require(0 <= offset < offset+size <= self.size, "read exceeds package")
        end = offset+size
        i = bisect_right(self.starts, offset)-1
        while offset < end:
            s = self.spans[i]
            stop = min(end, s.offset+s.size)
            yield Span(offset, stop-offset, s.kind, s.index, s.cls)
            offset = stop
            i += 1


def path_hash(name):
    """Two XXH32 lanes in the order used by CacheHash."""
    p1, p2, p3, p4, p5 = 2654435761, 2246822519, 3266489917, 668265263, 374761393
    mask = 0xffffffff

    def rot(x, n):
        x &= mask
        return ((x << n) | (x >> (32-n))) & mask

    def lane(seed):
        i = 0
        h = seed+p5
        if len(data) >= 16:
            v = [seed+p1+p2, seed+p2, seed, seed-p1]
            while i+16 <= len(data):
                for j, word in enumerate(struct.unpack_from("<4I", data, i)):
                    v[j] = rot(v[j]+word*p2, 13)*p1
                i += 16
            h = sum(rot(x, n) for x, n in zip(v, (1, 7, 12, 18)))
        h += len(data)
        while i+4 <= len(data):
            h = rot(h+struct.unpack_from("<I", data, i)[0]*p3, 17)*p4
            i += 4
        for byte in data[i:]:
            h = rot(h+byte*p5, 11)*p1
        h &= mask
        h = ((h ^ (h >> 15))*p2) & mask
        h = ((h ^ (h >> 13))*p3) & mask
        return h ^ (h >> 16)

    data = name.encode().lower()
    return lane(0) | (lane(p1) << 32)


def sha256(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def verify(root, archive, expected, manifest=None):
    require(sha256(archive) == expected, "MPK1 SHA-256 mismatch")
    files = {f.relative_to(root).as_posix(): f for f in root.rglob("*") if f.is_file()}
    require(bool(files), "empty input")
    with archive.open("rb") as f:
        header = f.read(64)
        magic, version, flags, block, n, m, blocks, strings, base, start, length, crc, reserved = \
            struct.unpack("<4s7I3Q2I", header)
        end = 64+24*n+32*m+8*blocks+strings
        require((magic, version, block, base, reserved) == (b"MPK1", 1, 65536, 64, 0) and
                flags <= 1 and 0 < m <= n == len(files) and start == (end+4095) & ~4095 and
                start <= 16 << 20 and start <= length == archive.stat().st_size <= 0x7fffffff, "MPK1 header")
        directory = f.read(end-64)
        require(zlib.crc32(header[:56]+directory) == crc, "MPK1 directory CRC")
        table = 24*n+32*m
        paths = directory[table+8*blocks:]
        members, seen, last = [[] for _ in range(m)], set(), 0
        ranges = []
        for key, off, count, zero, payload, parent in struct.iter_unpack("<QIHHII", directory[:24*n]):
            name = paths[off:off+count].decode()
            require(paths[off+count:off+count+1] == b"\0" and name in files and name.lower() not in seen and
                    not zero and payload < m and last <= key == path_hash(name) and
                    parent == path_hash(name.rpartition("/")[0]) & 0xffffffff, f"MPK1 entry {name}")
            ranges.append((off, off+count+1))
            last = key
            seen.add(name.lower())
            members[payload].append(name)
        # Entries are hash-sorted, strings are written in source order.
        cursor = 0
        for begin, stop in sorted(ranges):
            require(begin == cursor, "MPK1 string table gap or overlap")
            cursor = stop
        require(cursor == strings, "MPK1 trailing string table bytes")
        total, next_block, cursor = 0, 0, end
        for i, (off, raw, stored, first, count, codec, flag) in enumerate(
                struct.iter_unpack("<3QIHBB", directory[24*n:table])):
            require(members[i] and cursor <= off <= length-stored and off >= start and raw <= 0x7fffffff
                    and codec == flag <= 1, "MPK1 payload")
            require((not codec and not count and not first and raw == stored) or
                    (codec and first == next_block and count == (raw+65535)//65536 and
                     count and first+count <= blocks), "MPK1 block coverage")
            f.seek(cursor)
            require(off-cursor <= 16 << 20 and not any(f.read(off-cursor)), "MPK1 nonzero padding")
            for name in members[i]:
                f.seek(off)
                reference, actual = hashlib.sha256(), hashlib.sha256()
                with files[name].open("rb") as loose:
                    for j, at in enumerate(range(0, raw, 65536)):
                        take = min(65536, raw-at)
                        if codec:
                            size, checksum = struct.unpack_from("<II", directory, table+8*(first+j))
                            require(0 < size <= take and f.tell()+size <= off+stored, "MPK1 block size")
                            buf = f.read(size)
                            require(len(buf) == size and zlib.crc32(buf) == checksum, "MPK1 block CRC")
                            buf = decode(buf, take)
                        else:
                            buf = f.read(take)
                        src = loose.read(take)
                        require(len(buf) == take and src == buf, f"byte mismatch {name} at block {at}")
                        reference.update(src)
                        actual.update(buf)
                    require(not loose.read(1) and f.tell() == off+stored and reference.digest() == actual.digest(),
                            f"length or SHA mismatch {name}")
                total += raw
                if manifest:
                    manifest.writerow((name, raw, reference.hexdigest(), actual.hexdigest(), i, stored))
            cursor = off+stored
            next_block += count
        require(next_block == blocks and cursor == length, "MPK1 trailing data")
    return dict(files=n, payloads=m, blocks=blocks, bytes=total, packed=length, directory=end,
                aligned_index=start, first_payload=struct.unpack_from("<Q", directory, 24*n)[0], sha256=expected)



HEADER = ("order layer logical_path caller_tag backing offset size frame thread_role "
          "export_index export_class disk_offset stored_size").split()
LAYERS = {"package", "range", "export", "retained", "vfs", "stdio", "physical", "publish"}


def events(file):
    require(file.readline() == ("\t".join(HEADER)+"\n").encode(), "unexpected witness schema")
    count, crc = 0, 0
    for line in file:
        if line.startswith(b"#end\t"):
            require(count and line == f"#end\t{count}\t{crc:08x}\n".encode() and not file.read(1),
                    "trace CRC, count or trailing bytes")
            return
        require(line.endswith(b"\n") and b"\r" not in line, "expected LF in trace body")
        count += 1
        crc = zlib.crc32(line, crc)
        fields = line.removesuffix(b"\n").decode().split("\t")
        require(len(fields) == len(HEADER) and all(fields), f"bad event {count}")
        order, layer, path, tag, backing, off, size, frame, role, index, cls, disk, stored = fields
        off, size, index, disk, stored = map(int, (off, size, index, disk, stored))
        require(int(order) == count and layer in LAYERS and backing in ("loose", "mpk1", "mpk2", "amb")
                and min(int(frame), off, size, disk, stored) >= 0 and index >= -1
                and (size == 0) == (layer == "publish") and (index == -1) == (cls == "-")
                and (layer == "physical") == (stored > 0), f"invalid event {count}")
        yield count, layer, path, tag, backing, off, size, frame, role, index, cls
    raise ValueError("incomplete witness, missing footer")


@contextmanager
def outputs(paths, *, exclusive=False):
    """Stage beside each destination. Publish the summary last as the completion marker."""
    with ExitStack() as rollback, ExitStack() as cleanup:
        if not exclusive:
            # A failed rerun must invalidate the previous ledgers at this prefix.
            for path in paths:
                rollback.callback(path.unlink, missing_ok=True)
        with ExitStack() as streams:
            files = []
            for path in paths:
                file = streams.enter_context(tempfile.NamedTemporaryFile(
                    mode="w", dir=path.parent, suffix=".tmp", encoding="utf-8", newline="", delete=False))
                cleanup.callback(Path(file.name).unlink, missing_ok=True)
                files.append(file)
            yield files
        if not exclusive:
            paths[-1].unlink(missing_ok=True)
        for file, path in zip(files, paths):
            if exclusive:
                # Preserve --manifest's create-only contract even across concurrent runs.
                path.hardlink_to(file.name)
                rollback.callback(path.unlink, missing_ok=True)
            else:
                Path(file.name).replace(path)
        rollback.pop_all()


def trace(root, source, out):
    paths = [Path(str(out)+suffix) for suffix in (".spans.tsv", ".classes.tsv", ".json")]
    require(all(p.resolve() != source.resolve() for p in paths), "trace output aliases source")
    with outputs(paths) as files:
        return write_trace(root, source, out, *files)


def write_trace(root, source, out, log, classes, report):
    root = root.resolve(strict=True)
    packages, totals, layers, callers, paths = {}, Counter(), Counter(), Counter(), {}
    hits = reads = 0
    with source.open("rb") as file:
        ledger = csv.writer(log, delimiter="\t", lineterminator="\n")
        ledger.writerow(("order", "logical_path", "caller_tag", "layer", "backing", "frame", "thread_role",
                         "class", "export_index", "offset", "size", "classification"))
        for order, layer, name, tag, backing, offset, size, frame, role, index, cls in events(file):
            layers[layer] += 1
            callers[tag] += 1
            if layer == "publish" or not name.lower().endswith(".upk"):
                continue
            reads += 1
            if name not in paths:
                path = (root / name.replace("\\", "/")).resolve(strict=True)
                require(path.is_relative_to(root), f"outside cook: {name}")
                paths[name] = (path, path.relative_to(root).as_posix())
                if path not in packages:
                    try:
                        packages[path] = Package(path)
                    except (ValueError, OSError, struct.error) as error:
                        raise ValueError(f"{path}: {error}") from error
            path, label = paths[name]
            for span in packages[path].split(offset, size):
                require(index == -1 or (index == span.index and cls.lower() == span.cls.lower()),
                        f"{order}: incorrect export annotation {name} {index} {cls} vs {span}")
                require(backing != "amb" or span.kind == "amb_covered", f"{order}: AMB coverage mismatch")
                ledger.writerow((order, label, tag, layer, backing, frame, role, span.cls, span.index,
                                 span.offset, span.size, span.kind))
                totals[layer, tag, span.cls, span.kind] += span.size
                if span.kind == TAIL:
                    hits += 1
                    if hits == 1:
                        print(f"RED {TAIL}: {label} caller={tag} layer={layer} class={span.cls} "
                              f"export={span.index} offset={span.offset} size={span.size}", file=sys.stderr)
    require(reads, "no UPK reads in trace")
    writer = csv.writer(classes, delimiter="\t", lineterminator="\n")
    writer.writerow(("layer", "caller_tag", "class", "classification", "bytes"))
    for key, n in sorted(totals.items()):
        writer.writerow((*key, n))
    summary = dict(events=sum(layers.values()), layers=layers, callers=callers, upk_reads=reads,
                   tail_hits=hits, trace_sha256=sha256(source),
                   packages={p.relative_to(root).as_posix(): obj.sha256 for p, obj in packages.items()})
    report.write(json.dumps(summary, indent=2, sort_keys=True)+"\n")
    print(f"{reads} UPK events, {len(packages)} packages, {hits} forbidden spans in {out}.spans.tsv")
    return int(bool(hits))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    check = commands.add_parser("verify")
    check.add_argument("root", type=Path)
    check.add_argument("archive", type=Path)
    check.add_argument("sha256")
    check.add_argument("--manifest", type=Path)
    read = commands.add_parser("trace")
    read.add_argument("root", type=Path)
    read.add_argument("source", type=Path)
    read.add_argument("--out", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        if args.action == "trace":
            return trace(args.root, args.source, args.out)
        if args.manifest:
            with outputs([args.manifest], exclusive=True) as (file,):
                writer = csv.writer(file, delimiter="\t", lineterminator="\n")
                writer.writerow(("path", "bytes", "loose_sha256", "packed_sha256", "payload", "stored"))
                result = verify(args.root, args.archive, args.sha256, writer)
        else:
            result = verify(args.root, args.archive, args.sha256)
        print(json.dumps(result, sort_keys=True))
        return 0
    except (ValueError, OSError, struct.error) as error:
        print(f"RED invalid evidence: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
