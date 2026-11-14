#include "package.h"

#include <cstdio>

namespace amr {

NameTable& names() {
    static NameTable table;
    return table;
}

static bool parse_summary(Reader& r, PackageSummary& s, std::string* err) {
    if (r.u32() != kPackageTag) { *err = "bad package tag"; return false; }
    uint32_t v = r.u32();
    s.version = int(v & 0xFFFF);
    s.licensee = int(v >> 16);
    if (s.version != kSupportedVersion) {
        *err = "package version " + std::to_string(s.version) + " (only 690 is supported)";
        return false;
    }
    s.header_size = r.i32();
    s.folder = r.fstring();
    s.package_flags = r.u32();
    s.name_count = r.i32();
    s.name_offset = r.i32();
    s.export_count = r.i32();
    s.export_offset = r.i32();
    s.import_count = r.i32();
    s.import_offset = r.i32();
    s.depends_offset = r.i32();
    r.skip(4 * 3);  // import/export guid table offset and counts (v623+)
    r.skip(4);      // thumbnail table offset
    r.skip(16);     // package guid
    int32_t gens = r.i32();
    if (gens < 0 || gens > 1024) { *err = "bad generation count"; return false; }
    r.skip(size_t(gens) * 12);
    s.engine_version = r.i32();
    s.cooker_version = r.i32();
    s.compression_flags = r.u32();
    if (!r.ok()) { *err = "truncated summary"; return false; }
    if (s.compression_flags != 0) {
        *err = "package is still compressed; run tools/amr_unpack.py";
        return false;
    }
    return true;
}

std::unique_ptr<Package> Package::load(const std::string& name, std::vector<uint8_t> bytes,
                                       std::string* error) {
    std::string dummy;
    std::string* err = error ? error : &dummy;
    auto p = std::unique_ptr<Package>(new Package());
    p->name_ = name;
    p->fname_ = names().make(name);
    p->bytes_ = std::move(bytes);
    Reader r(p->bytes_.data(), p->bytes_.size(), true);
    PackageSummary& s = p->summary_;
    if (!parse_summary(r, s, err)) return nullptr;

    const int32_t limit = int32_t(p->bytes_.size());
    if (s.name_count < 0 || s.import_count < 0 || s.export_count < 0 || s.name_offset > limit ||
        s.import_offset > limit || s.export_offset > limit) {
        *err = "bad table counts/offsets";
        return nullptr;
    }

    r.seek(size_t(s.name_offset));
    p->names_.reserve(size_t(s.name_count));
    for (int32_t i = 0; i < s.name_count; ++i) {
        std::string t = r.fstring();
        r.u64();  // name flags
        p->names_.push_back(Name{names().intern(t), 0});
    }
    if (!r.ok()) { *err = "truncated name map"; return nullptr; }

    r.seek(size_t(s.import_offset));
    p->imports_.resize(size_t(s.import_count));
    for (auto& im : p->imports_) {
        im.class_package = p->read_name(r);
        im.class_name = p->read_name(r);
        im.outer = r.i32();
        im.name = p->read_name(r);
    }
    if (!r.ok()) { *err = "truncated import map"; return nullptr; }

    r.seek(size_t(s.export_offset));
    p->exports_.resize(size_t(s.export_count));
    for (auto& ex : p->exports_) {
        ex.class_index = r.i32();
        ex.super_index = r.i32();
        ex.outer = r.i32();
        ex.name = p->read_name(r);
        ex.archetype = r.i32();
        ex.object_flags = r.u64();
        ex.serial_size = r.i32();
        ex.serial_offset = r.i32();
        ex.export_flags = r.u32();
        int32_t net = r.i32();  // generation net object counts
        if (net < 0 || net > 4096) { r.fail(); break; }
        r.skip(size_t(net) * 4);
        r.skip(16);  // package guid (forced exports)
        r.skip(4);   // package flags (forced exports)
        if (ex.serial_size < 0 || ex.serial_offset < 0 ||
            int64_t(ex.serial_offset) + ex.serial_size > limit) {
            r.fail();
            break;
        }
    }
    if (!r.ok()) { *err = "truncated or invalid export map"; return nullptr; }
    for (const auto& ex : p->exports_) {
        auto bad = [&](int32_t i) { return i > s.export_count || -i > s.import_count; };
        if (bad(ex.class_index) || bad(ex.super_index) || bad(ex.outer) || bad(ex.archetype)) {
            *err = "export references an index out of range";
            return nullptr;
        }
    }
    return p;
}

std::unique_ptr<Package> Package::load_file(const std::string& path, std::string* error) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        if (error) *error = "cannot open " + path;
        return nullptr;
    }
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    std::vector<uint8_t> bytes(n > 0 ? size_t(n) : 0);
    size_t got = bytes.empty() ? 0 : std::fread(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
    if (got != bytes.size()) {
        if (error) *error = "short read " + path;
        return nullptr;
    }
    std::string base = path;
    size_t slash = base.find_last_of("/\\:");
    if (slash != std::string::npos) base = base.substr(slash + 1);
    size_t dot = base.find('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    return load(base, std::move(bytes), error);
}

Reader Package::export_reader(size_t i) const {
    const ExportEntry& e = exports_[i];
    return Reader(bytes_.data() + e.serial_offset, size_t(e.serial_size), true);
}

void Package::release_bytes() { std::vector<uint8_t>().swap(bytes_); }

Name Package::read_name(Reader& r) const {
    int32_t idx = r.i32();
    int32_t num = r.i32();
    if (idx < 0 || size_t(idx) >= names_.size()) {
        r.fail();
        return Name{};
    }
    return Name{names_[size_t(idx)].index, num};
}

Name Package::index_name(int32_t i) const {
    if (i > 0) return exports_[size_t(i - 1)].name;
    if (i < 0) return imports_[size_t(-i - 1)].name;
    return Name{};
}

std::string Package::path_of(int32_t i) const {
    std::string out;
    int guard = 0;
    while (i != 0 && guard++ < 64) {
        std::string n = names().str(index_name(i));
        out = out.empty() ? n : n + "." + out;
        i = i > 0 ? exports_[size_t(i - 1)].outer : imports_[size_t(-i - 1)].outer;
    }
    return out;
}

std::string Package::class_name_of_export(size_t e) const {
    int32_t c = exports_[e].class_index;
    if (c == 0) return "Class";
    return names().str(index_name(c));
}

}  // namespace amr
