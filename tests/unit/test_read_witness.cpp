#include "test.h"
#include "core/read_witness.h"
#include "core/vfs.h"
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <thread>
#include "temp_dir.h"

TEST(read_witness_disabled_does_not_evaluate_arguments) {
    int side_effect = 0;
    ME_WITNESS(++side_effect);
#ifdef ME_WITNESS_ACTIVE
    CHECK_EQ(side_effect, amr::witness::enabled() ? 1 : 0);
#else
    CHECK_EQ(side_effect, 0);
#endif
}

#ifdef ME_WITNESS_ACTIVE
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
#endif
