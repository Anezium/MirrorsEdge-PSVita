// Our side of image.py: one case a line on the input, one answer a line on the output. Floats are their bits.
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "core/ui/widget_image.h"

using namespace amr::ui;

namespace {
float number() {
    std::string word;
    std::cin >> word;
    const uint32_t bits = uint32_t(std::stoul(word, nullptr, 16));
    float v;
    std::memcpy(&v, &bits, 4);
    return v;
}
void put(float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    std::printf("%08x ", bits);
}
}  // namespace

int main() {
    std::string kind;
    while (std::cin >> kind) {
        int n[5];
        if (kind == "I") {
            for (int& v : n) std::cin >> v;
            int own;
            std::cin >> own;
            float size[2] = {number(), number()};
            ImageLook look;
            for (int i = 0; i < 2; ++i) look.adjust[i] = Adjust(n[i]), look.align[i] = uint8_t(n[2 + i]);
            for (float& v : look.padding) v = number();
            for (float& v : look.coordinates) v = number();
            ImageBox box;
            box.whole = n[4] != 0;
            for (float* v : {&box.x, &box.y, &box.w, &box.h, &box.extent[0], &box.extent[1]}) *v = number();
            for (float& v : box.coordinates) v = number();
            std::vector<Tile> out;
            image_tiles(size, own != 0, look, box, out);
            for (const Tile& t : out)
                for (float v : {t.x, t.y, t.w, t.h, t.u, t.v, t.ul, t.vl}) put(v);
        } else {
            std::cin >> n[0];
            Fade s;
            s.kind = Fade::Kind(n[0]);
            for (float* v : {&s.alpha, &s.target, &s.left, &s.last, &s.rate}) *v = number();
            const float clock = number(), dilation = number();
            float alpha = 0;
            bool done;
            const bool on = fade(s, clock, dilation, &alpha, &done);
            std::printf("%d %d %d ", on, s.kind, done);
            for (float v : {alpha, s.alpha, s.left, s.last}) put(v);
        }
        std::printf("\n");
    }
}
