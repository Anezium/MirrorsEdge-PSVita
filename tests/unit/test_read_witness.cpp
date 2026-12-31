#include "test.h"
#include "core/read_witness.h"
#include "core/vfs.h"
#include "core/cache_hash.h"
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <thread>
#include "temp_dir.h"

TEST(read_witness_disabled_does_not_evaluate_arguments) {
    int side_effect = 0;
    ME_WITNESS_SCOPE("outer");
    ME_WITNESS_SCOPE("inner");
    ME_WITNESS(++side_effect);
#ifdef ME_WITNESS_ACTIVE
    CHECK_EQ(side_effect, amr::witness::enabled() ? 1 : 0);
#else
    CHECK_EQ(side_effect, 0);
#endif
}

#ifdef ME_WITNESS_ACTIVE
#include "../../tools/mpk2.h"
#include <cstdlib>
#include <iterator>
#include <sstream>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <process.h>
#else
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

TEST(read_witness_reads_are_observational) {
    amrtest::TempDir dir("read-witness-XXXXXX");
    const auto path = dir.path + "/sample.bin";
    std::ofstream(path, std::ios::binary) << "0123456789";
    auto file = amr::vfs::File::open(path);
    CHECK(file);
    if (!file) return;
    char data[4]{};
    ME_WITNESS(amr::witness::frame(37));
    ME_WITNESS_SCOPE("test.reader");
    errno = EDOM;
    CHECK(file->read_at(3, data, 3));
    CHECK_EQ(errno, EDOM);
    CHECK(std::string(data) == "345");
    CHECK_EQ(file->tell(), 0u);
    std::thread worker([&] { CHECK_EQ(file->read(data, 3), 3u); });
    worker.join();
    CHECK(std::string(data) == "012");
    CHECK(!file->read_at(9, data, 2));
}

namespace {
using namespace amr::witness;

void emit_reads(const std::string& mode) {
    CHECK(enabled());
    frame(37);
    event("range", "sample.upk", "loose", 4, 1, "before");
    char bytes[8]{};
    if (mode == "packed") {
        amrtest::TempDir dir("hash-mpk2-XXXXXX");
        const auto src = std::filesystem::path(dir.path) / "src";
        std::filesystem::create_directory(src);
        const std::string expected = std::string(65536, 'a') + std::string(65536, 'b');
        std::ofstream(src / "data.bin", std::ios::binary) << expected;
        const auto archive = dir.path + "/test.mpk2";
        const auto root = dir.path + "/view";
        amr::mpk2::pack(archive, {src, {}, amr::mpk2::Common, true});
        CHECK(amr::vfs::mount_pack(archive, root));
        const auto path = root + "/data.bin";
        auto file = amr::vfs::File::open(path);
        std::string got(expected.size(), ' ');
        CHECK(file && file->read_at(0, got.data(), got.size()) && got == expected);
        uint64_t size = 0, hash = 0;
        CHECK(amr::cache_hash_file(path, &size, &hash));
        CHECK_EQ(size, expected.size());
        amr::vfs::unmount_pack(archive);
        return;
    }
    if (mode == "hash") {
        amrtest::TempDir dir("hash-XXXXXX");
        const auto path = dir.path + "/hash.bin";
        std::ofstream(path, std::ios::binary) << std::string(65543, 'x');
        uint64_t size = 0, hash = 0;
        amr::Sha256Digest digest{};
        CHECK(amr::sha256_file(path, &size, &digest));
        CHECK_EQ(size, 65543u);
        CHECK(amr::cache_hash_file(path, &size, &hash));
        CHECK_EQ(size, 65543u);
        return;
    }
    if (mode == "pipe" || mode == "short-pipe") {
        int fd[2];
#ifdef _WIN32
        const int result = _pipe(fd, 512, _O_BINARY);
#else
        const int result = pipe(fd);
#endif
        CHECK_EQ(result, 0);
        if (result) return;
        auto* writer = fdopen(fd[1], "wb");
        CHECK(writer);
        if (!writer) return;
        CHECK_EQ(std::fwrite("x0123", 1, 5, writer), 5u);
        std::fclose(writer);
        auto* input = fdopen(fd[0], "rb");
        CHECK(input);
        if (!input) return;
        opened(input, "pipe.upk", false);
        CHECK_EQ(std::setvbuf(input, nullptr, _IONBF, 0), 0);
        if (mode == "pipe") {
            // UCRT can report position zero on an untouched pipe. Prime it first.
            CHECK_EQ(std::fgetc(input), 'x');
            CHECK(std::ftell(input) < 0);
            CHECK_EQ(ME_WITNESS_FREAD("pipe", bytes, 1, 4, input), 4u);
            CHECK(std::string(bytes) == "0123");
        } else {
            CHECK_EQ(ME_WITNESS_FREAD("pipe", bytes, 4, 2, input), 1u);
            CHECK(std::string(bytes, 4) == "x012");
        }
        ME_WITNESS_FCLOSE(input);
    } else {
        amrtest::TempDir dir("trace-XXXXXX");
        const auto path = dir.path + "/sample.upk";
        std::ofstream(path, std::ios::binary) << "0123456";
        auto* input = ME_WITNESS_OPEN(path);
        CHECK(input);
        if (!input) return;
        if (mode == "reuse") {
            // Model a close followed by reuse of the very same FILE address.
            closed(input);
            CHECK_EQ(ME_WITNESS_GET("unregistered", input), '0');
        } else {
            ME_WITNESS_SCOPE("outer");
            ME_WITNESS_SCOPE("inner");
            CHECK_EQ(ME_WITNESS_FREAD("fallback", bytes, 4, 2, input), 1u);
            CHECK_EQ(ME_WITNESS_FCLOSE(input), 0);
            std::thread writers[2];
            for (auto& worker : writers) worker = std::thread([] {
                for (int i = 0; i < 256; ++i)
                    event("range", "worker.upk", "loose", i, 1, "worker");
            });
            for (auto& worker : writers) worker.join();
            return;
        }
        ME_WITNESS_FCLOSE(input);
    }
    event("range", "after.upk", "loose", 0, 1, "after");
}

// Start a fresh recorder, including its process initialization and final footer.
int child(const std::string& path, const char* mode) {
    const auto* old = std::getenv("ME_READ_WITNESS");
    const std::string saved = old ? old : "";
    setenv("ME_READ_WITNESS", path.c_str(), 1);
    setenv("ME_TEST_WITNESS_CHILD", mode, 1);
    const auto* exe = amrtest::executable;
    const char* test = "read_witness_trace";
    int code = -1;
#ifdef _WIN32
    code = int(_spawnl(_P_WAIT, exe, "witness", test, nullptr));
#else
    pid_t pid;
    char* args[] = {const_cast<char*>(exe), const_cast<char*>(test), nullptr};
    int status;
    if (!posix_spawnp(&pid, exe, nullptr, nullptr, args, environ) &&
        waitpid(pid, &status, 0) == pid && WIFEXITED(status)) code = WEXITSTATUS(status);
#endif
    unsetenv("ME_TEST_WITNESS_CHILD");
    if (saved.empty()) unsetenv("ME_READ_WITNESS");
    else setenv("ME_READ_WITNESS", saved.c_str(), 1);
    return code;
}

std::string contents(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
} // namespace

TEST(read_witness_mpk2_gather_and_stdio) {
    amrtest::TempDir dir("witness-packed-XXXXXX");
    const auto path = dir.path + "/packed.tsv";
    CHECK_EQ(child(path, "packed"), 0);
    std::istringstream lines(contents(path));
    std::string line;
    unsigned physical = 0, hashed = 0;
    while (std::getline(lines, line)) {
        if (line.find("/data.bin\t") == std::string::npos) continue;
        if (line.find("\tphysical\t") != std::string::npos) {
            if (physical < 2) {
                const auto at = physical ? "65536" : "0";
                CHECK(line.find(std::string("\tvfs\tmpk2\t") + at + "\t65536\t37\t") != std::string::npos);
            }
            ++physical;
        }
        if (line.find("\tstdio\t") != std::string::npos) {
            const auto at = hashed ? "65536" : "0";
            CHECK(line.find(std::string("\tcache_hash\tmpk2\t") + at + "\t65536\t37\t") != std::string::npos);
            ++hashed;
        }
    }
    CHECK(physical >= 2);
    CHECK_EQ(hashed, 2u);
}

TEST(read_witness_cache_hash_ranges) {
    amrtest::TempDir dir("witness-hash-XXXXXX");
    const auto path = dir.path + "/hash.tsv";
    CHECK_EQ(child(path, "hash"), 0);
    std::istringstream lines(contents(path));
    std::string line;
    unsigned ranges = 0;
    while (std::getline(lines, line)) {
        if (line.find("\tstdio\t") == std::string::npos) continue;
        const auto expected = ranges % 2 ? "65536\t7" : "0\t65536";
        CHECK(line.find(std::string("/hash.bin\tcache_hash\tloose\t") + expected + "\t37\t") != std::string::npos);
        ++ranges;
    }
    CHECK_EQ(ranges, 4u);
}

TEST(read_witness_trace) {
    if (const char* mode = std::getenv("ME_TEST_WITNESS_CHILD")) {
        emit_reads(mode);
        return;
    }
    amrtest::TempDir dir("witness-XXXXXX");
    const auto path = dir.path + "/valid.tsv";
    CHECK_EQ(child(path, "valid"), 0);
    const auto trace = contents(path);
    std::istringstream lines(trace);
    std::string line;
    CHECK(std::getline(lines, line) && line.find("order\tlayer\tlogical_path\t") == 0);
    unsigned count = 0;
    uint32_t crc = 0xffffffffu;
    unsigned seen[256]{};
    while (std::getline(lines, line) && line.rfind("#end", 0) != 0) {
        ++count;
        CHECK(line.find(std::to_string(count) + "\t") == 0);
        if (count == 2 || count == 3) {
            CHECK(line.find(count == 2 ? "\tstdio\t" : "\tphysical\t") != std::string::npos);
            CHECK(line.find("/sample.upk\tinner\tloose\t0\t7\t37\tmain\t-1\t-\t0\t" +
                            std::to_string(count == 2 ? 0 : 7)) != std::string::npos);
        } else if (count > 3) {
            unsigned offset;
            if (std::sscanf(line.c_str(), "%*u\trange\tworker.upk\tworker\tloose\t%u", &offset) == 1 &&
                offset < 256) ++seen[offset];
            CHECK(line.find("\t1\t37\tworker\t-1\t-\t0\t0") != std::string::npos);
        }
        for (unsigned char c : line + "\n") {
            crc ^= c;
            for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
        }
    }
    CHECK_EQ(count, 515u);
    for (auto n : seen) CHECK_EQ(n, 2u);
    char footer[64];
    std::snprintf(footer, sizeof footer, "#end\t%u\t%08x", count, unsigned(~crc));
    CHECK(line == footer && lines.peek() == EOF);
    CHECK_EQ(child(path, "valid"), 2);
    CHECK(trace == contents(path));
    CHECK_EQ(child(dir.path + "/missing/out", "valid"), 2);
    for (auto mode : {"pipe", "short-pipe", "reuse"}) {
        const auto bad = dir.path + "/" + mode;
        CHECK_EQ(child(bad, mode), 0);
        const auto rejected = contents(bad);
        CHECK(rejected.find("\tbefore\t") != std::string::npos);
        CHECK(rejected.find("#end") == std::string::npos);
        CHECK(rejected.find("after.upk") == std::string::npos);
        CHECK(rejected.find("unregistered") == std::string::npos);
    }
}
#endif
