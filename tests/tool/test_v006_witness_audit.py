import hashlib
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import v006_witness_audit as audit


def package(root, cls="StaticMesh"):
    data = bytearray(92)
    struct.pack_into("<II", data, 0, 0x9E2A83C1, 536 | (43 << 16))
    struct.pack_into("<ii", data, 20, 1, len(data))
    data += struct.pack("<i", len(cls)+1) + cls.encode() + bytes(9)
    struct.pack_into("<ii", data, 36, 1, len(data))
    data += bytes(28)
    start = len(data) + 72
    struct.pack_into("<ii", data, 28, 1, len(data))
    struct.pack_into("<i", data, 44, start)
    data += struct.pack("<i", -1) + bytes(28) + struct.pack("<ii", 40, start) + bytes(32)
    data += bytes(range(40))
    path = root / "example.upk"
    path.write_bytes(data)
    blocks = [b"T\x05", b"", bytes(range(4))]
    h = bytearray(260)
    struct.pack_into("<4sI", h, 0, b"AMB1", 3)
    h[8:136] = b"a"*128
    struct.pack_into("<6IQI", h, 136, 1, 1, 3, 2, 260, 266, len(data), zlib.crc32(data))
    i, off = 0, 260
    for j, raw in enumerate(blocks):
        n = len(raw)
        struct.pack_into("<5I", h, 176+j*20, n, int(n > 0), n, i, off)
        if n:
            struct.pack_into("<3I", h, 236+i*12, n, n, zlib.crc32(raw))
            off += n
            i += 1
    struct.pack_into("<I", h, 172, zlib.crc32(h))
    path.with_suffix(".amb").write_bytes(h+b"".join(blocks))
    return path, start


class Witness(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def test_bounds_and_crossings(self):
        path, start = package(self.root)
        spans = audit.Package(path)
        self.assertEqual([(s.kind, s.size) for s in spans.split(start-1, 41)], [
            ("header_or_tables", 1), ("amb_covered", 4), ("retained_native", 24),
            ("candidate_omitted_tail", 12)])
        self.assertEqual(next(spans.split(start+27, 1)).kind, "retained_native")
        self.assertEqual(next(spans.split(start+28, 1)).kind, "candidate_omitted_tail")
        with self.assertRaises(ValueError):
            list(spans.split(start+40, 1))

    def test_tail_policy(self):
        for cls in ("TextureMovie", "LightMapTexture2D", "SoundNodeWave", "Texture2D", "StaticMeshComponent"):
            path, start = package(self.root, cls)
            hit = next(audit.Package(path).split(start+4, 1))
            self.assertEqual((hit.kind, hit.index, hit.cls), ("candidate_omitted_tail", 0, cls))
        for cls in ("Level", "Model", "Polys", "SkeletalMesh", "AnimSequence", "FaceFXAnimSet"):
            path, start = package(self.root, cls)
            self.assertEqual(next(audit.Package(path).split(start+39, 1)).kind, "retained_native")

    def test_corrupt_companion_and_source(self):
        for ext in (".upk", ".amb"):
            path, _ = package(self.root)
            victim = path.with_suffix(ext)
            raw = bytearray(victim.read_bytes())
            raw[-1] ^= 1
            victim.write_bytes(raw)
            with self.assertRaises(ValueError):
                audit.Package(path)

    def test_gate_splits_and_fails_closed(self):
        path, pos = package(self.root)
        log, prefix = self.root / "reads.tsv", self.root / "result"
        def run(start, size, footer=True, index=0):
            line = (f"1\tphysical\t{path.name}\treader\tloose\t{start}\t{size}\t7\tmain\t"
                    f"{index}\tStaticMesh\t{start}\t{size}\n")
            trailer = f"#end\t1\t{zlib.crc32(line.encode()):08x}\n" if footer else ""
            log.write_bytes(("\t".join(audit.HEADER)+"\n"+line+trailer).encode())
            return audit.main(["trace", str(self.root), str(log), "--out", str(prefix)])
        self.assertEqual(run(pos, 28), 0)
        self.assertEqual(run(pos+27, 2), 1)
        self.assertIn(f"StaticMesh\t0\t{pos+28}\t1\tcandidate_omitted_tail",
                      prefix.with_suffix(".spans.tsv").read_text(encoding="utf-8"))
        self.assertEqual(run(pos, 1, footer=False), 2)
        self.assertEqual(run(pos, 1, index=1), 2)
        self.assertEqual(run(pos+40, 1), 2)

    def test_short_and_overlapping_lz4_matches(self):
        self.assertEqual(audit.decode(b"\x14x\x01\0\0", 9), b"x"*9)
        for block in (b"\x14x\x00\0", b"\x14x\x01", b"\xf0\xff"):
            with self.assertRaises(ValueError):
                audit.decode(block, 9)

    def test_archive_byte_identity_and_tamper(self):
        src = self.root / "loose"
        src.mkdir()
        (src / "a").write_bytes(b"xyz")
        archive = self.root / "test.mepak"
        raw = bytearray(4096)
        struct.pack_into("<4s7I3Q", raw, 0, b"MPK1", 1, 1, 65536, 1, 1, 0, 2, 64, 4096, 4099)
        struct.pack_into("<QIHHII", raw, 64, audit.path_hash("a"), 0, 1, 0, 0, audit.path_hash("") & 0xffffffff)
        struct.pack_into("<3QI HBB", raw, 88, 4096, 3, 3, 0, 0, 0, 0)
        raw[120:122] = b"a\0"
        struct.pack_into("<I", raw, 56, zlib.crc32(raw[:56]+raw[64:122]))
        raw.extend(b"xyz")
        archive.write_bytes(raw)
        digest = hashlib.sha256(raw).hexdigest()
        self.assertEqual(audit.verify(src, archive, digest)["bytes"], 3)
        for pos in (1, 64, 256, -1):
            altered = raw.copy()
            altered[pos] ^= 1
            archive.write_bytes(altered)
            with self.assertRaises(ValueError):
                audit.verify(src, archive, digest)
        for altered in (raw[:-1], raw+b"x", raw[:-1]+b"Z"):
            archive.write_bytes(altered)
            with self.assertRaises(ValueError):
                audit.verify(src, archive, hashlib.sha256(altered).hexdigest())


if __name__ == "__main__":
    unittest.main()
