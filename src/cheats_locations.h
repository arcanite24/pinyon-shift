#pragma once

#include <array>
#include <string_view>

#include "cheats_destination.h"

namespace pinyon_shift::cheats {

struct NamedDestination {
  std::string_view label;
  Destination point;
};

// Verified retail Colorado landmark coordinates extracted directly from
// media/Tracks/Colorado/Ribbon_00/GameObjs.xml (FESTIVAL_* / OUTPOST_* nodes)
// and verified parity render test routes.
inline constexpr std::array<NamedDestination, 10> kColoradoLandmarks = {{
    {"HORIZON FESTIVAL HUB", {-941.6f, -3.1f, -587.9f}},
    {"DAK'S GARAGE / AUTOSHOW", {-1029.6f, -9.0f, -146.7f}},
    {"CARSON TOWN", {-4277.0f, -7.1f, 1196.0f}},
    {"RED ROCK CANYON", {-6058.0f, 277.0f, -3923.0f}},
    {"FINLAY DAM & LAKE", {6673.0f, 245.0f, -709.0f}},
    {"BRECKENRIDGE ALPINE", {3375.8f, 126.3f, 2796.6f}},
    {"EASTERN MOUNTAINS OUTPOST", {6280.7f, 250.2f, 1703.0f}},
    {"NORTHERN RIDGE OUTPOST", {2150.6f, 228.3f, -6078.4f}},
    {"RED ROCK OUTPOST", {-5681.0f, 350.5f, -5301.0f}},
    {"CENTRAL HIGHWAY OUTPOST", {-1595.4f, 23.8f, -3319.7f}},
}};

// All 9 retail Colorado Barn Find locations extracted directly from
// media/Tracks/Colorado/Ribbon_00/GameObjs.xml (Obj0..Obj8 BF_*_CLOSEDC).
inline constexpr std::array<NamedDestination, 9> kBarnFindLocations = {{
    {"BARN 1: 1971 PLYMOUTH CUDA 426", {-1291.22f, 46.97f, -3502.27f}},
    {"BARN 2: 1992 BUGATTI EB110 SS", {1418.53f, 198.79f, -5366.79f}},
    {"BARN 3: 1965 SHELBY COBRA DAYTONA", {-4930.97f, -2.69f, 1625.91f}},
    {"BARN 4: 1981 BMW M1", {6309.88f, 140.81f, 453.34f}},
    {"BARN 5: 1957 FERRARI 250 TESTA ROSSA", {3201.19f, 131.30f, 3171.64f}},
    {"BARN 6: 1956 JAGUAR D-TYPE", {4329.17f, 174.19f, 991.17f}},
    {"BARN 7: 1954 MERCEDES-BENZ 300 SL", {2496.74f, 110.08f, 545.13f}},
    {"BARN 8: 1964 ASTON MARTIN DB5", {-6048.05f, 352.43f, -5732.10f}},
    {"BARN 9: 1958 ASTON MARTIN DBR1", {-2440.64f, 27.23f, -5376.83f}},
}};

}  // namespace pinyon_shift::cheats
