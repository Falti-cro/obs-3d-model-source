#include "../src/lightmap-diagnostics.hpp"
#include <iostream>

int main()
{
    const std::array<float,4> one{{1,1,1,1}}, zero{{0,0,0,0}};
    const auto full=lightmap_diag::decode({{1,1,1,1}},0.5,one,zero);
    const double expected=(2.0-0.01858136)*0.6;
    if(std::abs(full[0]-expected)>1e-8 ||
       std::abs(lightmap_diag::luminance(full)-expected)>1e-8) return 1;
    const auto dark=lightmap_diag::decode({{1,0,0,0}},0.5,one,{{0,0,0,-12}});
    if(dark[0]!=0.0 || dark[1]!=0.0 || dark[2]!=0.0) return 2;
    const auto chroma=lightmap_diag::decode({{0.5,0.25,1.0,0.0}},0.5,one,zero);
    if(!(chroma[2]>chroma[0] && chroma[0]>chroma[1])) return 3;
    const auto higher=lightmap_diag::decode({{1,1,1,0.5}},1.0,one,zero);
    const auto lower=lightmap_diag::decode({{1,1,1,0.5}},0.0,one,zero);
    if(!(higher[0]>lower[0])) return 4;
    std::cout << "Lightmap diagnostics reference decode OK\n";
    return 0;
}
