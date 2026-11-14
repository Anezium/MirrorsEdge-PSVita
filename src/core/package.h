// UE3 package file (version 690, licensee 0, big-endian, already decompressed
// by tools/amr_unpack.py). Reads the summary, name, import and export maps.
// Object bodies are parsed by the linker.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "names.h"
#include "stream.h"

namespace amr {

constexpr uint32_t kPackageTag = 0x9E2A83C1u;
constexpr int kSupportedVersion = 690;

// Object flags, high and low 32-bit halves of UE3's 64-bit EObjectFlags.
constexpr uint64_t RF_Native = 0x0400000000000000ull;
constexpr uint64_t RF_ClassDefaultObject = 0x0000000000000200ull;
constexpr uint64_t RF_ArchetypeObject = 0x0000000000000400ull;
constexpr uint64_t RF_HasStack = 0x0200000000000000ull;

struct PackageSummary {
    int version = 0;
    int licensee = 0;
    int32_t header_size = 0;
    std::string folder;
    uint32_t package_flags = 0;
    int32_t name_count = 0, name_offset = 0;
    int32_t export_count = 0, export_offset = 0;
    int32_t import_count = 0, import_offset = 0;
    int32_t depends_offset = 0;
    int32_t engine_version = 0;
    int32_t cooker_version = 0;
    uint32_t compression_flags = 0;
};

struct ImportEntry {
    Name class_package;
    Name class_name;
    int32_t outer = 0;  // package index: >0 export+1, <0 -(import+1), 0 none
    Name name;
};

struct ExportEntry {
    int32_t class_index = 0;
    int32_t super_index = 0;
    int32_t outer = 0;
    Name name;
    int32_t archetype = 0;
    uint64_t object_flags = 0;
    int32_t serial_size = 0;
    int32_t serial_offset = 0;
    uint32_t export_flags = 0;
};

class Package {
public:
    // Takes ownership of the bytes. Returns nullptr and sets *error on failure.
    static std::unique_ptr<Package> load(const std::string& name, std::vector<uint8_t> bytes,
                                         std::string* error);
    static std::unique_ptr<Package> load_file(const std::string& path, std::string* error);

    const std::string& name() const { return name_; }
    Name fname() const { return fname_; }
    const PackageSummary& summary() const { return summary_; }
    const std::vector<Name>& name_map() const { return names_; }
    const std::vector<ImportEntry>& imports() const { return imports_; }
    const std::vector<ExportEntry>& exports() const { return exports_; }
    const std::vector<uint8_t>& bytes() const { return bytes_; }

    // A reader positioned over one export's serialized body.
    Reader export_reader(size_t export_index) const;

    // Releases the in-memory file image. Only the name, import and export maps
    // and the linker's own copies (field graph, transcoded bytecode, property
    // values) remain, so this is safe once linking and instantiation are done.
    // Used on the Vita, where the nine packages' 100 MB of raw bytes would
    // otherwise stay in the 256 MiB newlib heap for the whole run.
    void release_bytes();
    // Reads an on-disk FName (int32 index into this package's name map, int32 number).
    Name read_name(Reader& r) const;
    // Name of the object a package index points at (export or import), "None" for 0.
    Name index_name(int32_t package_index) const;
    // Dotted path "Outer.Name" built from the outer chain inside this package,
    // with the package name first for exports.
    std::string path_of(int32_t package_index) const;
    std::string class_name_of_export(size_t export_index) const;

private:
    std::string name_;
    Name fname_;
    PackageSummary summary_;
    std::vector<uint8_t> bytes_;
    std::vector<Name> names_;
    std::vector<ImportEntry> imports_;
    std::vector<ExportEntry> exports_;
};

}  // namespace amr
