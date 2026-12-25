// The light rig of the front end's garage (the car pages) for the Remix backend: soft panels placed round the car on show, as in a car
// photographer's studio. The game lights that page with a baked map only, so a path traced car stood there in the dark.
// One line for each panel: name, position and aim (m, in the car's own frame from the middle of its floor area: left, up, forward), length
// and width (m), colour (linear), radiance, glow (the panel's own brightness where the paint and the floor mirror it).
// B3_REMIX_SHOWROOM=0: none; a file name: the rig is read from it, again whenever it changes (for trying looks in one run).
#pragma once
#include <cstdio>
#include <string>
#include <vector>

namespace b3gfx::showroom {

struct Panel { std::string name; float pos[3], aim[3], size[2], rgb[3], radiance, glow; };

inline constexpr const char* kRig =
    // a large soft box over the car: the broad sheen on bonnet, roof and boot
    "top      0    3.2  0     0   0   0     4.2 1.5   1.00 0.96 0.90   8    0\n"
    // thin tubes along both sides: the long lines that draw the shoulders and doors
    "line-l   2.0  2.5  0     0   0.7 0     5.0 0.06  0.72 0.86 1.00   26   3\n"
    "line-r  -2.0  2.5  0     0   0.7 0     5.0 0.06  1.00 0.88 0.72   26   3\n"
    // the main light from the front, warm, and a weaker cool one from the other side
    "key      4.0  2.6  2.6   0   0.5 0.6   1.4 0.8   1.00 0.88 0.74   5    0\n"
    "fill    -4.0  2.6  2.4   0   0.5 0.6   1.4 0.8   0.74 0.86 1.00   2    0\n"
    // edges in colour from behind: blue on one side, orange on the other
    "rim-l    3.2  2.8 -3.4   0   0.5 -0.8  1.6 0.7   0.08 0.32 1.00   46   0\n"
    "rim-r   -3.2  2.8 -3.4   0   0.5 -0.8  1.6 0.7   1.00 0.26 0.04   40   0\n"
    // the room behind the car, so that it stands before colour and not before black
    "wall-l   7.0  2.9 -9     10  0.0 -13   4.0 1.5   0.08 0.28 1.00   36   0\n"
    "wall-r  -7.0  2.9 -9    -10  0.0 -13   4.0 1.5   1.00 0.22 0.06   32   0\n";

inline std::vector<Panel> parse(const std::string& text) {
    std::vector<Panel> out;
    for (std::size_t at = 0; at < text.size();) {
        std::size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        const std::string l = text.substr(at, end - at);
        at = end + 1;
        Panel p;
        char n[32] = {};
        if (l.empty() || l[0] == '#' ||
            std::sscanf(l.c_str(), "%31s %f %f %f %f %f %f %f %f %f %f %f %f %f", n, &p.pos[0], &p.pos[1], &p.pos[2], &p.aim[0], &p.aim[1], &p.aim[2], &p.size[0], &p.size[1],
                        &p.rgb[0], &p.rgb[1], &p.rgb[2], &p.radiance, &p.glow) != 14)
            continue;
        if (!(p.size[0] > 0.0f && p.size[1] > 0.0f)) continue;
        p.name = n;
        out.push_back(p);
    }
    return out;
}

}  // namespace b3gfx::showroom
