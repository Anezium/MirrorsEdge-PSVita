// Separable PC resolve: PWL decode, tone and levels are tabled; luminance
// mixing and final display exponent remain exact. GPU table is half-float.
#pragma once
#include "vita/pc_post_math.h"
#include <array>
#include <cstdint>
#include <cstring>
namespace amr { namespace vita {
class PostLut {
public:
    static constexpr unsigned size = 4096;
    using Row = std::array<uint16_t,4>;
    std::array<Row,size> data{};
    float gamma = 0;
    static uint16_t half(float x) {
        uint32_t u; std::memcpy(&u,&x,4);
        int e=int((u>>23)&255)-127+15;
        if(e<=0) {
            if(e < -10) return 0;
            unsigned shift=unsigned(14-e),m=(u&0x7fffff)|0x800000;
            return uint16_t((m+((1u<<(shift-1))-1)+((m>>shift)&1))>>shift);
        }
        // Round to nearest even, including mantissa carry into the exponent.
        return uint16_t(((u+0xfffu+((u>>13)&1))>>13)-((127-15)<<10));
    }
    static float unhalf(uint16_t h) {
        return std::ldexp(float(h&1023),-24) * (h<1024 ? 1.f : 0.f)
            + (h>=1024 ? std::ldexp(1.f+float(h&1023)/1024.f,int(h>>10)-15) : 0.f);
    }
    bool rebuild(float g) {
        if (!(g>=1.f && g<=4.f) || gamma==g) return false;
        const auto& s=grade::chapter1_l1();
        for(unsigned i=0;i<size;++i) {
            float tone=1.f-std::exp2(-1.7f*xbox_gamma_to_linear_fast(float(i)/(size-1)));
            for(int k=0;k<3;++k) data[i][k]=half(std::pow(std::max(std::fabs(grade::saturate(tone-s.shadows[k])/s.highlights[k]),1.e-6f),s.midtones[k]));
            data[i][3]=half(1.f);
        }
        gamma=g; return true;
    }
    void apply(const float in[3],float out[3]) const {
        float q[3];
        for(int k=0;k<3;++k) {
            float x=grade::saturate(in[k])*(size-1);unsigned a=unsigned(x),b=std::min(a+1,size-1);float f=x-a;
            q[k]=unhalf(data[a][k])*(1-f)+unhalf(data[b][k])*f;
        }
        float gray=(q[0]*.3f+q[1]*.59f+q[2]*.11f)*.35f;
        for(int k=0;k<3;++k) out[k]=std::pow(std::max(grade::saturate(gray+q[k]*.65f),1.e-6f),1.f/gamma);
    }
};
}}
