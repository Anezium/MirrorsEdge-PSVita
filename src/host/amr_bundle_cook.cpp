#include "core/activation_bundle.h"
#include "core/package.h"
#include "core/body_blob.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>

int main(int argc,char** argv) {
    if(argc!=5){std::cerr<<"amr_bundle_cook p|c SOURCE NAME OUTDIR\n";return 2;}
    char kind=argv[1][0];std::string error,row;std::vector<uint8_t> raw;
    auto begin=std::chrono::steady_clock::now();amr::package_body_blob_enabled(false);amr::bundle_config({});
    if(kind=='p') {
        auto p=amr::Package::load_file(argv[2],amr::Package::Mode::kStream,&error);
        if(!p||!p->cook_activation(&raw,&error)){std::cerr<<error<<'\n';return 1;}
    } else {
        std::ifstream f(argv[2],std::ios::binary);raw.assign(std::istreambuf_iterator<char>(f),{});
        if(raw.size()<160 || std::string(reinterpret_cast<const char*>(raw.data()),4)!="ALC1")return 1;
    }
    uint32_t reserve=kind=='c'?amr::bundle_word(raw.data()+24)*64u+8u:0;
    if(!amr::bundle_write(argv[2],kind,argv[3],raw,reserve,argv[4],&row,&error)){std::cerr<<error<<'\n';return 1;}
    std::cout<<row<<'\n';
    double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
    std::cerr<<"cook "<<kind<<' '<<argv[3]<<" raw="<<raw.size()<<" ms="<<ms<<'\n';
}
