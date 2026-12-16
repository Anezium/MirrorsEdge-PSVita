// Separable PC resolve: PWL decode, tone and levels are tabled; luminance
// mixing and final display exponent remain exact for London. W1Combat has
// no cross-channel mixing and folds display gamma into the half-float table.
#pragma once
#include "core/me_post.h"
#include "vita/pc_post_math.h"
#include <algorithm>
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
    PostVolume volume = PostVolume::London;
    bool me_curves = false;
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
    void build_me(const MePost& post, float g) {
        // The colour target stores exposed linear light through the GXM
        // piecewise transfer. Undo it before applying PC gamma and the curves.
        for (unsigned i = 0; i < size; ++i) {
            const float linear = xbox_gamma_to_linear_fast(float(i) / (size - 1));
            const float x = std::pow(std::max(.0001f, linear), 1.f / g);
            for (int k = 0; k < 3; ++k) data[i][k] = half(post.evaluate(x, k));
            data[i][3] = half(1.f);
        }
        gamma = g;
        me_curves = true;
    }
    bool rebuild(float g, PostVolume next = PostVolume::London) {
        if (!(g>=1.f && g<=4.f) || (!me_curves && gamma==g && volume==next)) return false;
        me_curves = false;
        const auto& s=post_settings(next);
        for(unsigned i=0;i<size;++i) {
            float tone=1.f-std::exp2(-1.7f*xbox_gamma_to_linear_fast(float(i)/(size-1)));
            for(int k=0;k<3;++k) {
                const float level=grade::saturate(tone-s.shadows[k])/s.highlights[k];
                float q=std::pow(std::max(std::fabs(level),1.e-6f),s.midtones[k]);
                if (next==PostVolume::W1Combat)
                    q=std::pow(std::max(grade::saturate(q),1.e-6f),1.f/g);
                data[i][k]=half(q);
            }
            data[i][3]=half(1.f);
        }
        volume=next; gamma=g; return true;
    }
    void apply(const float in[3],float out[3]) const {
        float q[3];
        for(int k=0;k<3;++k) {
            float x=grade::saturate(in[k])*(size-1);unsigned a=unsigned(x),b=std::min(a+1,size-1);float f=x-a;
            q[k]=unhalf(data[a][k])*(1-f)+unhalf(data[b][k])*f;
        }
        if (me_curves || volume==PostVolume::W1Combat) {
            std::copy_n(q,3,out);
            return;
        }
        float gray=(q[0]*.3f+q[1]*.59f+q[2]*.11f)*.35f;
        for(int k=0;k<3;++k) out[k]=std::pow(std::max(grade::saturate(gray+q[k]*.65f),1.e-6f),1.f/gamma);
    }
};
}}
