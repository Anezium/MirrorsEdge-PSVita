import hashlib
import io
from contextlib import redirect_stderr
from unittest.mock import patch
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import v006_witness_audit as audit


def package(root, cls="StaticMesh", count=1):
    data = bytearray(92)
    struct.pack_into("<II", data, 0, 0x9E2A83C1, 536 | (43 << 16))
    struct.pack_into("<ii", data, 20, 1, len(data))
    data += struct.pack("<i", len(cls)+1) + cls.encode() + bytes(9)
    struct.pack_into("<ii", data, 36, 1, len(data))
    data += bytes(28)
    start = len(data) + 72*count
    struct.pack_into("<ii", data, 28, count, len(data))
    struct.pack_into("<i", data, 44, start)
    data += (struct.pack("<i", -1) + bytes(28) + struct.pack("<ii", 40, start) + bytes(32))*count
    data += bytes(range(40))
    path = root / "example.upk"
    path.write_bytes(data)
    blocks = [b"T"+b"\x05"*count, b"", bytes(range(4))*count]
    h = bytearray(260)
    struct.pack_into("<4sI", h, 0, b"AMB1", 3)
    h[8:136] = b"a"*128
    struct.pack_into("<6IQI", h, 136, count, count, 3, 2, 260, 261+5*count, len(data), zlib.crc32(data))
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
        for cls in ("MorphTarget", "TextureMovie", "LightMapTexture2D", "SoundNodeWave", "Texture2D", "StaticMeshComponent"):
            path, start = package(self.root, cls)
            hit = next(audit.Package(path).split(start+4, 1))
            self.assertEqual((hit.kind, hit.index, hit.cls), ("candidate_omitted_tail", 0, cls))
        for cls in ("Level", "Model", "Polys", "SkeletalMesh", "AnimSequence", "FaceFXAsset", "FaceFXAnimSet"):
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

    def record(self, start=0, layer="range", name="example.upk", tag="reader", backing="loose",
               order=1, count=1, corrupt_crc=False, trailing=b"", ending="\n"):
        line = (f"{order}\t{layer}\t{name}\t{tag}\t{backing}\t{start}\t1\t7\tmain\t-1\t-\t0\t"
                f"{int(layer == 'physical')}{ending}").encode()
        crc = zlib.crc32(line) ^ int(corrupt_crc)
        log = self.root / "reads.tsv"
        log.write_bytes(("\t".join(audit.HEADER)+"\n").encode() + line +
                        f"#end\t{count}\t{crc:08x}\n".encode() + trailing)
        return log

    def audit_trace(self, root=None, **options):
        return audit.main(["trace", str(root or self.root), str(self.record(**options)),
                           "--out", str(self.root / "result")])

    def test_morph_hit_in_each_layer(self):
        _, start = package(self.root, "MorphTarget")
        for layer in ("package", "range", "export", "retained", "vfs", "stdio", "physical"):
            with self.subTest(layer=layer):
                self.assertEqual(self.audit_trace(start=start+4, layer=layer), 1)
        self.assertEqual(self.audit_trace(start=start+4, layer="stdio", tag="level_collision.sample"), 1)
        self.assertEqual(self.audit_trace(start=start+4, backing="amb"), 2)
        self.assertEqual(self.audit_trace(start=start+3, backing="amb"), 0)

    def test_overlapping_exports(self):
        path, _ = package(self.root, count=2)
        with self.assertRaisesRegex(ValueError, "overlapping exports"):
            audit.Package(path)

    def test_amb_block_crc(self):
        path, _ = package(self.root)
        amb = path.with_suffix(".amb")
        data = bytearray(amb.read_bytes())
        data[260] ^= 1  # Unused byte before the index. Only the block CRC detects it.
        amb.write_bytes(data)
        with self.assertRaisesRegex(ValueError, "AMB block CRC"):
            audit.Package(path)

    def test_trace_integrity(self):
        package(self.root)
        for kwargs in (dict(order=2), dict(count=2), dict(corrupt_crc=True), dict(trailing=b"x"),
                       dict(name="example.bin"), dict(ending="\r\n"), dict(tag="bad\rtag")):
            with self.subTest(kwargs=kwargs):
                self.assertEqual(self.audit_trace(**kwargs), 2)

    def test_existing_outside_cook(self):
        cook = self.root / "cook"
        cook.mkdir()
        outside, _ = package(self.root)
        for name in ("../example.upk", str(outside.resolve())):
            with self.subTest(name=name), redirect_stderr(io.StringIO()) as errors:
                self.assertEqual(self.audit_trace(root=cook, name=name), 2)
                self.assertIn("outside cook", errors.getvalue())

    def test_trace_cleanup(self):
        package(self.root)
        self.assertEqual(self.audit_trace(), 0)
        files = set(self.root.iterdir())
        results = {self.root / ("result"+suffix) for suffix in (".spans.tsv", ".classes.tsv", ".json")}
        self.assertTrue(results <= files)
        self.assertEqual(self.audit_trace(corrupt_crc=True), 2)
        self.assertEqual(set(self.root.iterdir()), files-results)
        self.assertEqual(self.audit_trace(), 0)
        self.assertEqual(set(self.root.iterdir()), files)

    def test_publish_failure_rolls_back(self):
        package(self.root)
        files = set(self.root.iterdir()) | {self.root / "reads.tsv"}
        replace = Path.replace

        def fail_second(file, target):
            if target.name == "result.classes.tsv":
                raise OSError("cannot publish classes")
            return replace(file, target)

        with patch.object(Path, "replace", fail_second):
            self.assertEqual(self.audit_trace(), 2)
        self.assertEqual(set(self.root.iterdir()), files)

    def test_invalid_last_lz4_token(self):
        with patch.object(audit, "lz4", None):
            self.assertEqual(audit.decode(bytes.fromhex("12 61 01 00 10 62"), 8), b"aaaaaaab")
            with self.assertRaises(ValueError):
                audit.decode(bytes.fromhex("12 61 01 00 1f 62"), 8)

    def archive(self):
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
        return src, archive, raw

    def test_archive_members_and_digest(self):
        src, archive, raw = self.archive()
        digest = hashlib.sha256(raw).hexdigest()
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            audit.verify(src, archive, "0"*64)
        (src / "missing").write_bytes(b"xyz")
        with self.assertRaisesRegex(ValueError, "MPK1 header"):
            audit.verify(src, archive, digest)
        (src / "a").unlink()  # Same count but an unexpected member.
        with self.assertRaisesRegex(ValueError, "MPK1 entry"):
            audit.verify(src, archive, digest)

    def test_padding_and_string_table(self):
        src, archive, raw = self.archive()
        raw[256] = 1
        archive.write_bytes(raw)
        with self.assertRaisesRegex(ValueError, "padding"):
            audit.verify(src, archive, audit.sha256(archive))
        raw[256] = 0
        for offset, strings in ((0, b"a\0xy\0"), (3, b"xy\0a\0")):
            with self.subTest(offset=offset):
                raw[120:125] = strings
                struct.pack_into("<I", raw, 72, offset)
                struct.pack_into("<I", raw, 28, len(strings))
                struct.pack_into("<I", raw, 56, zlib.crc32(raw[:56]+raw[64:125]))
                archive.write_bytes(raw)
                with self.assertRaisesRegex(ValueError, "string table"):
                    audit.verify(src, archive, audit.sha256(archive))

    def test_manifest_cleanup(self):
        src, archive, raw = self.archive()
        manifest = self.root / "files.tsv"
        args = ["verify", str(src), str(archive), audit.sha256(archive), "--manifest", str(manifest)]
        files = set(self.root.iterdir())
        (src / "a").write_bytes(b"bad")
        self.assertEqual(audit.main(args), 2)
        self.assertEqual(set(self.root.iterdir()), files)
        (src / "a").write_bytes(raw[-3:])
        self.assertEqual(audit.main(args), 0)
        contents = manifest.read_bytes()
        self.assertEqual(len(contents.splitlines()), 2)
        self.assertEqual(audit.main(args), 2)
        self.assertEqual(manifest.read_bytes(), contents)
        self.assertEqual(set(self.root.iterdir()), files | {manifest})

    def test_manifest_cleanup_after_member(self):
        src, archive, raw = self.archive()
        raw.append(0)
        struct.pack_into("<Q", raw, 48, len(raw))
        struct.pack_into("<I", raw, 56, zlib.crc32(raw[:56]+raw[64:122]))
        archive.write_bytes(raw)
        files = set(self.root.iterdir())
        with redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(audit.main(["verify", str(src), str(archive), audit.sha256(archive),
                                         "--manifest", str(self.root / "files.tsv")]), 2)
        self.assertIn("MPK1 trailing data", errors.getvalue())
        self.assertEqual(set(self.root.iterdir()), files)

    def test_archive_byte_identity_and_tamper(self):
        src, archive, raw = self.archive()
        digest = hashlib.sha256(raw).hexdigest()
        self.assertEqual(audit.verify(src, archive, digest)["bytes"], 3)
        for pos in (1, 64, 256, -1):
            altered = raw.copy()
            altered[pos] ^= 1
            archive.write_bytes(altered)
            with self.assertRaises(ValueError):
                audit.verify(src, archive, digest)
        archive.write_bytes(raw[:-1]+b"Z")
        with self.assertRaisesRegex(ValueError, "byte mismatch a at block 0"):
            audit.verify(src, archive, audit.sha256(archive))
        for altered in (raw[:-1], raw+b"x"):
            archive.write_bytes(altered)
            with self.assertRaises(ValueError):
                audit.verify(src, archive, hashlib.sha256(altered).hexdigest())


if __name__ == "__main__":
    unittest.main()
