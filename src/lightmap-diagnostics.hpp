#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace lightmap_diag {
// CPU diagnostic mirror of UnrealBakedIrradiance in model.effect.
// Inputs are the normalized RGBA coefficients from the uploaded texture.
// Nearest texel samples are approximate; GPU filtering is not reproduced.
inline std::array<double,3> decode(const std::array<double,4>& coeff,
                                  double residual,
                                  const std::array<float,4>& scale,
                                  const std::array<float,4>& add)
{
    const double logL=(coeff[3]+(residual-0.5)/255.0)*scale[3]+add[3];
    const double luminance=std::max(0.0,std::exp2(std::clamp(logL,-32.0,32.0))-0.01858136)*0.6;
    std::array<double,3> rgb{};
    for(std::size_t c=0;c<3;++c)
        rgb[c]=luminance*std::max(0.0,coeff[c]*coeff[c]*scale[c]+add[c]);
    return rgb;
}
inline double luminance(const std::array<double,3>& rgb)
{
    return 0.2126*rgb[0]+0.7152*rgb[1]+0.0722*rgb[2];
}
}
