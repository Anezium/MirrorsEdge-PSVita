#include "test.h"
#include "temp_dir.h"
#define ME_STRIP_UPK_TEST
#include "../../tools/me_strip_upk.cpp"

namespace {
template<class F> void refused(const char* reason, F run) {
    try {
        run();
        CHECK(false);
    } catch (const std::runtime_error& error) {
        CHECK(std::string(error.what()).find(reason) != std::string::npos);
    }
}

TEST(strip_delivery_index_guards) {
    amrtest::TempDir tmp("strip-index-XXXXXX");
    const auto src = fs::path(tmp.path)/"input";
    fs::create_directories(src/"E0/collision");
    save(src/"E0/collision/Map.alc",{0});
    const auto input = src.string(), output = (fs::path(tmp.path)/"out").string();
    const char* args[] = {"strip","--in",input.c_str(),"--out",output.c_str(),"--inventory","--rekey-alc"};
    refused("requires --rekey-alc",[&] { strip_upk(6,args); });
    refused("missing source index",[&] { strip_upk(7,args); });
    write_text(src/"E0/alc3.sources","@"+std::string(64,'0'));
    refused("stale alc3.sources",[&] { strip_upk(7,args); });
    CHECK(!fs::exists(output));
}

TEST(strip_delivery_collision_guards) {
    amrtest::TempDir tmp("strip-rekey-XXXXXX");
    auto input = fs::path(tmp.path)/"Map.alc", output = fs::path(tmp.path)/"out.alc";
    Bytes data(alc3::kHeader);
    auto append = [&](const std::string& value) {
        size_t at = data.size();
        data.resize(at+4);
        put(data,at,uint32_t(value.size()));
        data.insert(data.end(),value.begin(),value.end());
    };
    append(alc3::kSolidsAlgorithm);
    append("pc-placed-components-2");
    append("Map");
    data.resize(data.size()+44);
    put(data,data.size()-4,1u);
    append("Map");
    auto key = data.size();
    data.resize(key+40);
    put(data,key,uint64_t(20));
    auto end = data.size();
    data.resize(end+sizeof(alc3::Front));
    std::memcpy(data.data(),"ALC3",4);
    put(data,4,uint32_t(alc3::kSolidsVersion));
    put(data,8,uint32_t(data.size()));
    put(data,12,uint32_t(end-alc3::kHeader));
    put(data,end,uint32_t(data.size()));
    put(data,128,checksum(data,data.size()));
    save(input,data);
    Sources sources;
    auto& source = sources[Sha256Digest{}];
    source.original = 20;
    source.size = 10;
    source.names.insert("Map");
    auto other = input.parent_path()/"Other.alc";
    save(other,data);
    refused("wrong collision level",[&] { rekey(other,output,sources); });
    rekey(input,output,sources);
    CHECK(fs::file_size(output) == data.size());
    source.original = 21;
    refused("missing original UPK",[&] { rekey(input,output,sources); });
    source.original = 20;
    source.names.clear();
    refused("missing original UPK",[&] { rekey(input,output,sources); });
    source.names.insert("Map");
    data[key+8] ^= 1;
    put(data,128,checksum(data,data.size()));
    save(input,data);
    refused("missing original UPK",[&] { rekey(input,output,sources); });
    data[128] ^= 1;
    save(input,data);
    refused("bad ALC front checksum",[&] { rekey(input,output,sources); });
}
} // namespace
