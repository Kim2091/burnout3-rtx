// night_lights.cpp -- see night_lights.h. Moved from view.cpp (nightlights1, stage 1 of the night lights editor): the
// code is View's as it was, with View's state passed in.
#include "night_lights.h"
#include "lights_file.h"
#include "b3port/fileio.h"
#include "b3port/user_dir.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <functional>
#include <map>
#include <set>

namespace b3night {

std::string route_region(const std::string& route) {
    std::string r = route;
    while (!r.empty() && (r.back() == '/' || r.back() == '\\')) r.pop_back();
    const std::size_t a = r.find_last_of("/\\");
    if (a == std::string::npos) return {};
    const std::string parent = r.substr(0, a);
    const std::size_t b = parent.find_last_of("/\\");
    return b == std::string::npos ? parent : parent.substr(b + 1);
}

const std::vector<NightLampName>& night_lamp_names(const std::string& region) {
    using K = NightLampName;
    static const float kCobra[4] = {0.0f, 0.72f, 0.4f, 1.0f};   // the post atlas' cobra head (bk_post, CTY_Post, VYD_Post, CST_trafPost)
    static const float kHkLens[4] = {0.0f, 0.45f, 0.13f, 0.9f};  // HK_post: the lens strip
    auto head = [](const char* n, int tint, const float* r) { K k{n, tint, K::kHead}; std::memcpy(k.uv, r, sizeof k.uv); return k; };
    // round 3b: the ceiling light fittings of tunnels, covered roads and underpasses (tint 2, cool white), the lit part
    static const float kWhole[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    static const float kHkPanel[4] = {0.25f, 0.68f, 0.75f, 0.93f};   // HK_Tunnel01: the lit panel under the grille
    static const float kTopStrip[4] = {0.0f, 0.0f, 1.0f, 0.12f};     // WF_illumnated1: the strip light (the rest a sign)
    static const float kDStrip[4] = {0.0f, 0.0f, 1.0f, 0.2f};        // ATB_Tunnel_DLight: the strip light
    static const float kFurnitLens[4] = {0.66f, 0.39f, 1.0f, 0.77f};  // p1lamps: R_furnit3's white lens panel (the rest: a
                                                                      // traffic light, a sign, the housing, the pole metal)
    static const std::map<std::string, std::vector<NightLampName>> names = {
        {"AS", {{"HK_Spotlight", 1}, {"HK_DockLite", 1}, head("HK_post", 0, kHkLens), head("bk_post", 0, kCobra),
                {"bk_riverlamps", 1}, {"KS_lamppost", 0, K::kPost, {0.25f, 0.0f, 0.5f, 1.0f}},
                head("HK_INS_LightRig", 2, kWhole), head("HK_Tunnel01", 2, kHkPanel)}},
        {"EU", {{"light", 1}, {"walllamp", 1}, {"lamppost", 1}, {"riverside_lamppost", 1}, {"ATB_Lamp", 0}, {"ATB_LampostG", 0},
                {"ATB_Lamp_Toll", 0}, {"R_Triplelampost", 0}, {"pole", 0}, {"VYD_FancyLampost", 1}, head("VYD_Post", 0, kCobra), head("R_furnit3", 1, kFurnitLens),
                head("ATB_Tunnel_Light", 2, kWhole), head("ATB_Tunnel_DLight", 2, kDStrip)}},
        {"US", {{"Chgo_GrnLpst_03", 0}, {"Chgo_GrnLpst_New", 0}, {"Chgo_OrnateLamp", 1}, {"GL_streetlight2", 0},
                {"WF_OrnateLamp1", 1}, {"WF_LAMP_Post", 0},
                // (not WF_gaslamp1-5 / 2b / OLD1, WF_Glamp1 / 1b: despite the names, building facades of the Gaslamp
                // quarter -- their windows are '%' fixtures)
                {"WF_Cparklight2", 0}, {"WF_trampost", 1}, head("CTY_Post", 0, kCobra),
                head("CST_trafPost", 0, kCobra), head("Chgo_TunLght", 2, kWhole), head("WF_illumnated1", 2, kTopStrip)}},
    };
    static const std::vector<NightLampName> none;
    const auto it = names.find(region);
    return it == names.end() ? none : it->second;
}

// round 3b: an LED sign family in the fixture tables: an entry "prefix*!" matches every texture whose name starts with
// the prefix (the sign's wordings and animation frames: bk_warnsigna / b and their frames 3..12, ATB_Sign_Info_Text_A3..
// A15, Chgo_AccidentSign_Words / Words2, Freeway_info_slow / speed)
bool night_led_family(const std::string& entry, const std::string& name) {
    return entry.size() > 2 && entry[entry.size() - 1] == '!' && entry[entry.size() - 2] == '*' &&
           name.compare(0, entry.size() - 2, entry, 0, entry.size() - 2) == 0;
}

// TUNNEL LIGHTS (§35.4): the textures of tunnel and underpass light fittings per region (the lamp table's tint-2 entries
// and the fittings that only glow: wall and roof lamps without a pool of their own)
bool night_tunnel_fitting(const std::string& region, const std::string& name) {
    static const std::map<std::string, std::vector<std::string>> extra = {
        {"AS", {"HK_INS_LightRigTop", "HK_Tunnel03"}},   // (xboxglow: HK_Tunnel03's roof strip, by its glow mask)
        {"EU", {"ATB_TunnelB", "ATB_TunnelRnd", "R_tunnel_A", "ATB_LightDecals"}},
        {"US", {"GL_tunnel_light"}},
    };
    for (const NightLampName& l : night_lamp_names(region))
        if (l.tint == 2 && name == l.name) return true;
    const auto it = extra.find(region);
    if (it != extra.end())
        for (const std::string& e : it->second)
            if (e == name) return true;
    return false;
}

// nightlights (§17.2, D.2): what gives light at night, by texture name, one table per region (the TRACKS/<region>
// folder of the route): tunnel lamps, neon, lit signs and shop fronts, lit advertising panels, traffic and lane signals,
// lamp heads with their own texture. Found with $B3_NIGHT_TEXLOG (1: textures drawn inside tunnels, 2: every texture
// drawn) and each checked by eye in night shots with $B3_NIGHT_FIXTURES. A plain name glows where its texel is bright
// (the brightest channel above ~0.6, so coloured neon keeps its colour and the housing, the frame or the painted part
// stays dark); a name ending in '*' glows whole (a backlit panel, where a threshold would speckle a photograph), one in '+' is a billboard
// lit by floodlights (nightfix: lit by its fixtures in the beam pass, night_board_load, the board a faint warm base);
// round 3 (nightfix): '^' a shop front (its glass bright and warm, the rest a warm wash), '%' a facade with windows
// (each window -- the texture's grid of dark glass, View::night_window_grid -- lit or not by a hash of where it is, in
// warm, neutral or cool light).
// Painted signs, posters, road signs and road markings are left out.
const std::vector<std::string>& night_fixture_names(const std::string& region) {
    static const std::map<std::string, std::vector<std::string>> names = {
        // Asia (HK)
        {"AS", {
            "HK_INS_LightRig", "HK_INS_LightRigTop",          // the tunnel's ceiling light rigs (AS/C2_V1)
            "HK_Spotlight", "HK_ResLite",                     // lamps under the terminal roof, lit residential windows
            "HK_Neon!", "HK_Shop01^", "HK_DepStore",          // neon (with the tunnel's lane X / arrow), shop fronts, the store
            "bk_Lit_inter1", "bk_Lit_inter2",                 // lit interiors
            "HK_BigBilly01*", "HK_BigBilly02*", "HK_BigBilly03*", "HK_BigBilly04*",   // billboards (backlit)
            "HK_OfficalADV01*", "HK_OfficalADV02*",           // advertising panels (backlit)
            "KS_lantern",                                     // the lanterns of the island route (AS/C3_V2)
            "bk_billboards2+", "bk_skytrainads+", "KS_adverts+",   // billboards and posters lit by floodlights (nightfix)
            // round 3b (nightfix): neon and LED ('!': the tubes / dots saturated and bright, a coloured halo), the
            // road-closure LED boards, retro-reflective signs ('~': bright when the headlights face them)
            // (an LED family by name prefix, "name*!": every wording and animation frame of the sign, e.g. bk_warnsignb4..12)
            "bk_neonsigns!", "bk_marketneonsigns!", "bk_marketneonsigns2!", "bk_warnsign*!", "Arrows!", "Barrier!", "HK_Tunnel01",
            "bk_diagonalwarningsign~", "bk_lollypoparrow~", "HK_Yellowarrow~", "KS_sign_arrow~", "HK_Armco_warn~",
            "HK_DockLite", "KS_lamppost",                     // lamp heads (street lights, night_lamp_names)
            // round 3 (nightfix): shop fronts ('^') and facades with windows ('%'), checked by eye in day views
            "bk_shopbot2^", "bk_shopbot3^", "bk_shopbot3_New^", "bk_shopbot4^", "bk_shopbot5^", "bk_shopbot6_New^",
            "bk_charkrungshops^", "bk_marketshops2^", "bk_shopcentre1^", "KS_shop01^", "KS_shop02^", "KS_shop03^",
            "HK_BrownWindow%", "HK_CityBuilding%", "HK_OfficeBase%", "HK_BD_Buildings01%", "HK_BD_buildings002%", "HK_TerBuild%",
            "KS_apartments01%", "KS_apartments02%", "KS_apartments03%", "KS_apartments04%", "KS_apartments05%",
            "KS_apartments06%", "KS_apartmentside01%", "KS_apartmentside02%", "KS_buildingside%", "KS_buildingside02%",
            "bk_building1%", "bk_building2%", "bk_building3%", "bk_building4%", "bk_building5%", "bk_building6%",
            "bk_building8%", "bk_building12%", "bk_buildings1%", "bk_charkrungflats1%", "bk_charkrungflats2%",
            "bk_citybuildings1%", "bk_dttowers%", "bk_freewayoffice1%", "bk_freewayoffice2%", "bk_freewayoffice5%",
            "bk_freewayoffice6%", "bk_freewayoffice7%", "bk_hotel3page1%", "bk_marketbuilding1%", "bk_marketbuilding1b%",
            "bk_riverhotel1b%", "bk_riverhotel2bot%", "bk_rivertowers%", "bk_ShopTop4Glass%", "bk_shoptop1%",
            "bk_shoptop2%", "bk_shoptop3%", "bk_shoptop5%", "bk_shoptop6%", "bk_downtown_bd%",
        }},
        // Europe
        {"EU", {
            "light", "walllamp",                              // the street lamps' heads, wall lamps (EU/P1_V2's town)
            "lamppost", "riverside_lamppost", "ATB_Lamp", "ATB_LampostG", "R_Triplelampost",   // lamp posts: their lit heads
            "shop1^", "nushop1^", "nushop2^", "nushop3^", "nushop4^",
            "nushop5^", "nushop6^", "nushop7^", "nushop8^",   // the lit shop fronts (EU/P1_V2; round 3: '^')
            // round 3 (nightfix): shop fronts ('^') and facades with windows ('%')
            "ShopFront_1^", "ShopFront_2^", "ShopFront_4^", "ShopFront_5a^", "ShopFront_5b^", "ShopFront_6^", "ShopFront_7a^",
            "ShopFront_7b^", "ShopFront_8^", "ShopFront_9^", "ShopFront_10^", "ShopFront_11^", "ShopFront_12^",
            "ShopFront_14^", "R_Shop_01^", "R_Shop_02^", "R_Shop_03^", "R_Shop_04^", "R_Shop_05^", "R_Shop_06^",
            "R_Shop_07^", "R_cafeteria^",
            "Win_1%", "Win_2%", "Win_3%", "Win_4%", "Win_5%", "Win_6%", "Win_7%", "Win_8%", "Win_9%", "Win_10%", "Win_11%",
            "Win_12%", "Win_14%", "Win_15%", "Win_16%", "Win_17%", "Win_18%", "R_Flats01%", "R_Flats02%", "R_Flats03%",
            "R_flat_04%", "R_Hotel01%", "R_Hotel02%", "R_Hotel03%", "R_Hotelblocks%", "R_Hotelblocks2%", "R_Hotelblocks3%",
            "R_Building_01%", "R_Building_02%", "R_Building_03%", "R_Building_04%", "R_Building_05%", "R_Tower01%",
            "R_H1_build01%", "R_House01%", "R_House04%", "ATB_Apartements%", "ATB_ApartementsA%", "ATB_BuildsA%",
            "ATB_BuildsB%", "ATB_BuildsC%", "ATB_BuildsD%", "ATB_Tower%", "HouseFront_1%",
            "HouseFront_2%", "HouseFront_3%", "HouseFront_4%", "HouseFront_5%", "HouseFront_6%", "newbuilding1%", "newalleyGRNDlit^",   // (left out: newalleyUP, pale panes on a darker wall; shinybuilding, large
            // panels; newbuilding and ATB_Vien_Builds, collages, not a grid of windows)
            "ATB_SunHouses%", "R_Blocks_03%",
            "R_Blocks_04%", "R_Blocks_05%",
            "trafficbox",                                     // the traffic lights
            "ATB_Sign_Info_Flash*!",                          // the motorway's lit information boards (EU/C1_V1)
            "Freeway_info*!", "ATB_Sign_Info_Text*!", "ATB_Signs_Elec!", "ATB_Grn_Arrow!", "Arrows!", "Barrier!",
            "ATB_Tunnel_Light", "ATB_Tunnel_DLight",         // (round 3b) LED signs, lane signals, tunnel fittings
            "Arrow_1~", "Arrow_1a~", "R_Arrow_1~", "R_Warning_Marker~", "armco_Stripey~",
            "adboard*", "ATB_Billbds1*", "VIEN_Billbds3*",    // billboards (backlit)
            "ATB_Billbds2+", "R_Adv+", "R_Advs02+",           // billboards lit by floodlights (nightfix)
        }},
        // USA
        {"US", {
            "WF_illumnated1",                                 // the strip lights of US/C1_V1's covered road
            "Chgo_TunLght",                                   // the city's tunnel lamps
            "Chgo_ShopSigns!", "Chgo_UpT_Shop^", "Chgo_UpT_Shop_03^",  // shop signs, neon and shop fronts (US/C2_V2)
            "Chgo_AccidentSign*!", "ATB_Signs_Elec!", "Arrows!", "Barrier!", "GL_tunnel_light",   // (round 3b) LED, fittings
            "Chgo_RdClosed~", "GL_RdClosed~", "CP_Yell_Chev~", "P2P_freeway_laneblocker~",
            // round 3 (nightfix): shop fronts ('^') and facades with windows ('%')
            "Chgo_UpT_Shop_02^", "GL_SHOP1^", "GL_SHOP1b^", "GL_SHOP2^", "GL_SHOP2b^", "GL_SHOP3^", "GL_SHOP3b^", "GL_SHOP4^",
            "GL_SHOP4b^", "WF_hoteldoor^",
            "Chgo_UpTWin_04%", "Chgo_UpTWin_05%", "Chgo_UpTWin_06%", "Chgo_UpTWin_07%", "Chgo_UpTWin_08%", "Chgo_UpTWin_09%",
            "Chgo_UpTWin_10%", "Chgo_UpTWin_11%", "Chgo_UpTWin_01_Frame%", "Chgo_Hotel_02Win_Frame%", "CST_hotelnaut%",
            "HotelM1%", "WF_ApartM1%", "WF_apartment1%", "WF_build1%", "WF_build3%", "WF_hotel1%", "WF_hotel1b%",
            "WF_hotel4a%", "WF_hotel4b%", "WF_office1%", "SD_Build1%", "GL_SHOPTOP1%", "GL_SHOPTOP1b%", "GL_SHOPTOP2%",
            "GL_SHOPTOP2b%", "GL_SHOPTOP4%", "GL_SHOPTOP4b%", "GL_housewalton%", "GL_cabinwind%",
            "Chgo_Dwn_Bck%", "Chgo_DwnT_01%", "Chgo_City_Bck%", "Chgo_City_Bck_02%", "Chgo_City_Bck_03%", "Chgo_UpT_04_Frame%",
            "Chgo_DwnTN_01%", "Chgo_DwnTN_02%", "Chgo_DwnTN_03%", "Chgo_DwnTN_04%", "Chgo_DwnTN_05%", "Chgo_UpT_01N_Frame%",
            "Chgo_BldSide_01%", "Chgo_UpT_Feature_02%",
            "Chgo_words*!",                                   // lit lettering (round 3b: neon)
            "Chgo_TrafficBox", "WF_tlightPost",               // the traffic lights
            "WF_gaslampSHOP1^",                               // the waterfront's gas-lamp shop front (US/C1_V2)
            "Chgo_GrnLpst_03", "Chgo_GrnLpst_New", "Chgo_OrnateLamp", "GL_streetlight2", "WF_OrnateLamp1",
            "WF_LAMP_Post",                                   // lamp posts: their lit heads
            "WF_gaslamp1%", "WF_gaslamp2%", "WF_gaslamp2b%", "WF_gaslamp3%", "WF_gaslamp4%", "WF_gaslamp5%", "WF_gaslampOLD1%",
            "WF_Glamp1%", "WF_Glamp1b%",                      // the Gaslamp quarter's facades (not lamps): lit windows
            "Chgo_BigAdverts_03*", "AXE_AD_TSUNAMI*", "AXE_AD_VOODOO*", "AXE_AD_PHOENIX*",   // billboards (backlit)
            "Chgo_BigAdverts+", "Chgo_BigAdverts_02+", "GL_marina_billboard+", "GL_resort_advert+",   // lit by floodlights (nightfix)
        }},
    };
    static const std::vector<std::string> none;
    const auto it = names.find(region);
    return it == names.end() ? none : it->second;
}

// The lamps of the region's table into `night_streets_out` (fittings_only: the tunnel and underpass fittings, tint 2:
// TUNNEL LIGHTS by day, §35.4)
// paintfit (night_lights.h): a triangle's UV extent (in its middle's repeat) within the square grown by kHeadFit of its size
// (painttube: a triangle -- world points, UVs -- that fits the square in the repeat of its middle, or is small)
static bool paint_face_fits(const float sq[4], const float P[3][3], const float U[3][2]) {
    float edge = 0;
    for (int c = 0; c < 3; ++c) {
        const int c2 = (c + 1) % 3;
        edge = std::max(edge, std::sqrt((P[c2][0] - P[c][0]) * (P[c2][0] - P[c][0]) + (P[c2][1] - P[c][1]) * (P[c2][1] - P[c][1]) +
                                        (P[c2][2] - P[c][2]) * (P[c2][2] - P[c][2])));
    }
    if (edge < kHeadPaintFace) return true;
    const float mu = std::floor((U[0][0] + U[1][0] + U[2][0]) / 3.0f), mv = std::floor((U[0][1] + U[1][1] + U[2][1]) / 3.0f);
    return head_face_fits(sq, std::min({U[0][0], U[1][0], U[2][0]}) - mu, std::max({U[0][0], U[1][0], U[2][0]}) - mu,
                          std::min({U[0][1], U[1][1], U[2][1]}) - mv, std::max({U[0][1], U[1][1], U[2][1]}) - mv);
}

bool head_face_fits(const float uv[4], float ulo, float uhi, float vlo, float vhi) {
    const float gu = kHeadFit * (uv[2] - uv[0]), gv = kHeadFit * (uv[3] - uv[1]);
    return ulo >= uv[0] - gu && uhi <= uv[2] + gu && vlo >= uv[1] - gv && vhi <= uv[3] + gv;
}

void build_lamps(const b3asset::Model& m, const std::string& region, const std::string& route, bool fittings_only,
                 std::vector<NightStreet>& night_streets_out, const std::vector<NightLampName>* names,
                 std::set<std::array<int, 3>>* head_cells, bool flat_heads, std::set<std::array<int, 3>>* painted_cells) {
    std::vector<NightStreet>& night_streets = night_streets_out;
    night_streets.clear();
    std::vector<NightLampName> list = names ? *names : night_lamp_names(region);
    if (fittings_only) list.erase(std::remove_if(list.begin(), list.end(), [](const NightLampName& l) { return l.tint != 2; }), list.end());
    if (list.empty()) return;
    const auto t0 = std::chrono::steady_clock::now();
    constexpr float kCell = 1.5f;
    struct Cell { float lo[3], hi[3], top[3]; int tint; int kind; bool used; int unit; };
    using Key = std::pair<int, int>;
    std::map<Key, Cell> cells;
    std::map<Key, float> ground;   // the lowest listed point per cell (lamp and post triangles alike)
    std::vector<std::array<float, 3>> pts;   // (for the arm's tip: every lamp vertex, by cell)
    std::map<Key, std::vector<std::uint32_t>> cell_pts;
    // lampsign2 (the owner's ask): a texture with two or more head squares (Chicago's GrnLpst_03: the lens under the head
    // and a strip the head's sides share with the whole arm) -- a face counts only touching (kHeadTouch) a face of another
    // of its squares: the head, where they meet; the arm and the pole's bits alone are no lamp and do not glow
    struct HeadFace { float lo[3], hi[3]; int rect; std::size_t draw; std::uint32_t first; };
    std::map<std::string, std::vector<HeadFace>> head_faces;   // (by texture, its squares' faces)
    std::set<std::pair<std::size_t, std::uint32_t>> lone;      // (draw, first index: a face touching no other square's)
    std::set<std::pair<std::size_t, std::uint32_t>> addon;     // (lampsign5: an add-on square's face kept: glows, no lamp)
    std::vector<bool> in_square(list.size(), false);           // (flathead: a triangle's middle in the entry's square)
    std::map<std::size_t, std::set<std::array<int, 3>>> large_box;   // (painttube: larger faces' box cells, by entry, kept below if no coverage)
    // lampsign5 / tunnelpanel (night_lights.h): which of a texture's squares are add-ons -- after the first kHeadMain, and
    // small beside them (an add-on is part of a head: a lens, the piece under it); a square as large is a head of its own
    std::map<std::string, std::vector<bool>> addon_square;
    {
        std::map<std::string, std::vector<float>> areas;
        for (const NightLampName& e : list)
            if (e.kind == NightLampName::kHead) areas[e.name].push_back((e.uv[2] - e.uv[0]) * (e.uv[3] - e.uv[1]));
        for (const auto& [name, a] : areas) {
            std::vector<bool>& v = addon_square[name];
            v.assign(a.size(), false);
            if (int(a.size()) <= kHeadMain) continue;
            const float main = *std::min_element(a.begin(), a.begin() + kHeadMain);
            for (std::size_t k = std::size_t(kHeadMain); k < a.size(); ++k) v[k] = a[k] < kAddonArea * main;
        }
    }
    const auto is_addon = [&](const std::string& name, int k) {
        const auto it = addon_square.find(name);
        return it != addon_square.end() && k >= 0 && std::size_t(k) < it->second.size() && it->second[std::size_t(k)];
    };
    const auto world = [&](const b3asset::DrawRange& d, std::uint32_t i, float w[3][3], float& u, float& v) {
        const float* T = d.transform >= 0 && std::size_t(d.transform) < m.transforms.size() ? m.transforms[std::size_t(d.transform)].data() : nullptr;
        u = v = 0;
        for (int c = 0; c < 3; ++c) {
            const b3asset::Vertex& vx = m.vertices[m.indices[i + std::uint32_t(c)]];
            const float* p = vx.pos;
            for (int k = 0; k < 3; ++k) w[c][k] = T ? T[k] * p[0] + T[4 + k] * p[1] + T[8 + k] * p[2] + T[12 + k] : p[k];
            u += vx.uv[0] / 3.0f;
            v += vx.uv[1] / 3.0f;
        }
        u -= std::floor(u);
        v -= std::floor(v);
    };
    {
        std::map<std::string, int> squares;
        for (const NightLampName& e : list) if (e.kind == NightLampName::kHead && !e.painted) ++squares[e.name];   // (painted: no fittings)
        for (std::size_t di = 0; di < m.draws.size(); ++di) {
            const b3asset::DrawRange& d = m.draws[di];
            if (d.texture < 0 || std::size_t(d.texture) >= m.textures.size()) continue;
            const std::string& name = m.textures[std::size_t(d.texture)].name;
            const auto sq = squares.find(name);
            if (sq == squares.end() || sq->second < 2) continue;
            for (std::uint32_t i = d.first_index; i + 2 < d.first_index + d.index_count && i + 2 < m.indices.size(); i += 3) {
                float w[3][3], u, v;
                world(d, i, w, u, v);
                int r = -1, k = 0;
                for (const NightLampName& e : list) {
                    if (e.kind != NightLampName::kHead || name != e.name) continue;
                    if (u >= e.uv[0] && u <= e.uv[2] && v >= e.uv[1] && v <= e.uv[3]) { r = k; break; }
                    ++k;
                }
                if (r < 0) continue;
                HeadFace f{};
                for (int q = 0; q < 3; ++q) { f.lo[q] = std::min({w[0][q], w[1][q], w[2][q]}); f.hi[q] = std::max({w[0][q], w[1][q], w[2][q]}); }
                f.rect = r;
                f.draw = di;
                f.first = i;
                head_faces[name].push_back(f);
            }
        }
        // (the faces by 1 m cell of their box's low corner; each face against the others nearby: touching ones join one
        // fitting (union-find), and a face touching another square's is marked. A fitting of one square -- two squares
        // for two separate lamps, a billboard's -- keeps all its faces; one of several keeps the marked alone)
        for (auto& [name, all] : head_faces) {
            std::vector<HeadFace> fs, extra;
            for (const HeadFace& f : all) (!is_addon(name, f.rect) ? fs : extra).push_back(f);
            std::map<std::array<int, 3>, std::vector<std::size_t>> grid;
            for (std::size_t j = 0; j < fs.size(); ++j)
                grid[{int(std::floor(fs[j].lo[0])), int(std::floor(fs[j].lo[1])), int(std::floor(fs[j].lo[2]))}].push_back(j);
            std::vector<std::size_t> up(fs.size());
            for (std::size_t j = 0; j < fs.size(); ++j) up[j] = j;
            const std::function<std::size_t(std::size_t)> root = [&](std::size_t x) { while (up[x] != x) x = up[x] = up[up[x]]; return x; };
            std::vector<bool> marked(fs.size(), false);
            for (std::size_t j = 0; j < fs.size(); ++j) {
                const HeadFace& a = fs[j];
                for (int x = int(std::floor(a.lo[0] - kHeadReach)); x <= int(std::floor(a.hi[0] + kHeadTouch)); ++x)
                    for (int y = int(std::floor(a.lo[1] - kHeadReach)); y <= int(std::floor(a.hi[1] + kHeadTouch)); ++y)
                        for (int z = int(std::floor(a.lo[2] - kHeadReach)); z <= int(std::floor(a.hi[2] + kHeadTouch)); ++z) {
                            const auto it = grid.find({x, y, z});
                            if (it == grid.end()) continue;
                            for (const std::size_t o : it->second) {
                                if (o == j) continue;
                                const HeadFace& b = fs[o];
                                float d2 = 0;
                                for (int q = 0; q < 3; ++q) {
                                    const float g = std::max({0.0f, a.lo[q] - b.hi[q], b.lo[q] - a.hi[q]});
                                    d2 += g * g;
                                }
                                if (d2 > kHeadTouch * kHeadTouch) continue;
                                up[root(j)] = root(o);
                                if (b.rect != a.rect) marked[j] = true;
                            }
                        }
            }
            std::map<std::size_t, unsigned> rects;   // (a fitting's squares, a bit each)
            for (std::size_t j = 0; j < fs.size(); ++j) rects[root(j)] |= 1u << std::min(fs[j].rect, 31);
            // (lampsign3, the owner's: a fitting of one square counts when it is a box, kHeadBox or more every way -- a head
            // of the strip alone; the banners' rods and flat bits on Chicago's posts, sharing the strip, are thin or flat)
            std::map<std::size_t, std::array<float, 6>> box;
            for (std::size_t j = 0; j < fs.size(); ++j) {
                auto it = box.find(root(j));
                if (it == box.end()) it = box.emplace(root(j), std::array<float, 6>{1e9f, 1e9f, 1e9f, -1e9f, -1e9f, -1e9f}).first;
                for (int q = 0; q < 3; ++q) { it->second[q] = std::min(it->second[q], fs[j].lo[q]); it->second[3 + q] = std::max(it->second[3 + q], fs[j].hi[q]); }
            }
            for (std::size_t j = 0; j < fs.size(); ++j) {
                const unsigned r = rects[root(j)];
                const auto& b = box[root(j)];
                const bool thin = std::min({b[3] - b[0], b[4] - b[1], b[5] - b[2]}) < kHeadBox;
                if ((r & (r - 1)) != 0 ? !marked[j] : thin) lone.insert({fs[j].draw, fs[j].first});
            }
            // (lampsign5: an add-on square's face is kept touching a kept face of the first two; the rest are lone)
            for (const HeadFace& a : extra) {
                bool keep = false;
                for (int x = int(std::floor(a.lo[0] - kHeadReach)); x <= int(std::floor(a.hi[0] + kHeadTouch)) && !keep; ++x)
                    for (int y = int(std::floor(a.lo[1] - kHeadReach)); y <= int(std::floor(a.hi[1] + kHeadTouch)) && !keep; ++y)
                        for (int z = int(std::floor(a.lo[2] - kHeadReach)); z <= int(std::floor(a.hi[2] + kHeadTouch)) && !keep; ++z) {
                            const auto it = grid.find({x, y, z});
                            if (it == grid.end()) continue;
                            for (const std::size_t o : it->second) {
                                const HeadFace& b = fs[o];
                                if (lone.count({b.draw, b.first})) continue;
                                float d2 = 0;
                                for (int q = 0; q < 3; ++q) {
                                    const float g = std::max({0.0f, a.lo[q] - b.hi[q], b.lo[q] - a.hi[q]});
                                    d2 += g * g;
                                }
                                if (d2 <= kHeadTouch * kHeadTouch) { keep = true; break; }
                            }
                        }
                (keep ? addon : lone).insert({a.draw, a.first});
            }
        }
    }
    if (flat_heads) {   // headfoot (night_lights.h): a post's pieces far below its head (its foot) neither glow nor light
        struct Face { float lo[3], hi[3]; std::size_t draw; std::uint32_t first; };
        std::map<std::string, std::vector<Face>> by_tex;
        for (std::size_t di = 0; di < m.draws.size(); ++di) {
            const b3asset::DrawRange& d = m.draws[di];
            if (d.texture < 0 || std::size_t(d.texture) >= m.textures.size()) continue;
            const std::string& name = m.textures[std::size_t(d.texture)].name;
            bool any = false;
            for (const NightLampName& e : list) any = any || (e.kind == NightLampName::kHead && e.name == name && !e.painted);
            if (!any) continue;
            for (std::uint32_t i = d.first_index; i + 2 < d.first_index + d.index_count && i + 2 < m.indices.size(); i += 3) {
                if (lone.count({di, i})) continue;
                float w[3][3], u, v;
                world(d, i, w, u, v);
                bool in = false;
                for (const NightLampName& e : list)
                    if (e.kind == NightLampName::kHead && e.name == name && u >= e.uv[0] && u <= e.uv[2] && v >= e.uv[1] && v <= e.uv[3]) { in = true; break; }
                if (!in) continue;
                Face f{};
                for (int q = 0; q < 3; ++q) { f.lo[q] = std::min({w[0][q], w[1][q], w[2][q]}); f.hi[q] = std::max({w[0][q], w[1][q], w[2][q]}); }
                f.draw = di;
                f.first = i;
                by_tex[name].push_back(f);
            }
        }
        for (auto& [name, fs] : by_tex) {
            // the pieces: faces touching (boxes kHeadTouch apart), union-find over a 1 m grid of their low corners
            std::map<std::array<int, 3>, std::vector<std::size_t>> grid;
            for (std::size_t j = 0; j < fs.size(); ++j) grid[{int(std::floor(fs[j].lo[0])), int(std::floor(fs[j].lo[1])), int(std::floor(fs[j].lo[2]))}].push_back(j);
            std::vector<std::size_t> up(fs.size());
            for (std::size_t j = 0; j < fs.size(); ++j) up[j] = j;
            const std::function<std::size_t(std::size_t)> root = [&](std::size_t x) { while (up[x] != x) x = up[x] = up[up[x]]; return x; };
            for (std::size_t j = 0; j < fs.size(); ++j) {
                const Face& a = fs[j];
                for (int x = int(std::floor(a.lo[0] - kHeadReach)); x <= int(std::floor(a.hi[0] + kHeadTouch)); ++x)
                    for (int y = int(std::floor(a.lo[1] - kHeadReach)); y <= int(std::floor(a.hi[1] + kHeadTouch)); ++y)
                        for (int z = int(std::floor(a.lo[2] - kHeadReach)); z <= int(std::floor(a.hi[2] + kHeadTouch)); ++z) {
                            const auto it = grid.find({x, y, z});
                            if (it == grid.end()) continue;
                            for (const std::size_t o : it->second) {
                                if (o == j) continue;
                                const Face& b = fs[o];
                                float d2 = 0;
                                for (int q = 0; q < 3; ++q) {
                                    const float g = std::max({0.0f, a.lo[q] - b.hi[q], b.lo[q] - a.hi[q]});
                                    d2 += g * g;
                                }
                                if (d2 <= kHeadTouch * kHeadTouch) up[root(j)] = root(o);
                            }
                        }
            }
            std::map<std::size_t, std::array<float, 6>> box;   // (each piece's box)
            for (std::size_t j = 0; j < fs.size(); ++j) {
                auto it = box.find(root(j));
                if (it == box.end()) it = box.emplace(root(j), std::array<float, 6>{1e9f, 1e9f, 1e9f, -1e9f, -1e9f, -1e9f}).first;
                for (int q = 0; q < 3; ++q) { it->second[q] = std::min(it->second[q], fs[j].lo[q]); it->second[3 + q] = std::max(it->second[3 + q], fs[j].hi[q]); }
            }
            // the posts: pieces whose middles are kFootPost or less apart across (x / z), joined; a piece whose top is more
            // than kFootDrop below the bottom of its post's highest piece is a foot
            std::vector<std::size_t> keys;
            for (const auto& [r, b] : box) keys.push_back(r);
            std::vector<std::size_t> pu(keys.size());
            for (std::size_t j = 0; j < keys.size(); ++j) pu[j] = j;
            const std::function<std::size_t(std::size_t)> proot = [&](std::size_t x) { while (pu[x] != x) x = pu[x] = pu[pu[x]]; return x; };
            for (std::size_t a = 0; a < keys.size(); ++a)
                for (std::size_t b = a + 1; b < keys.size(); ++b) {
                    const auto& p = box[keys[a]];
                    const auto& q = box[keys[b]];
                    const float dx = 0.5f * (p[0] + p[3] - q[0] - q[3]), dz = 0.5f * (p[2] + p[5] - q[2] - q[5]);
                    if (dx * dx + dz * dz <= kFootPost * kFootPost) pu[proot(a)] = proot(b);
                }
            std::map<std::size_t, std::size_t> top;   // (post -> its highest piece, by its top)
            for (std::size_t j = 0; j < keys.size(); ++j) {
                auto it = top.find(proot(j));
                if (it == top.end() || box[keys[j]][4] > box[keys[it->second]][4]) top[proot(j)] = j;
            }
            std::set<std::size_t> foot;
            for (std::size_t j = 0; j < keys.size(); ++j)
                if (box[keys[j]][4] < box[keys[top[proot(j)]]][1] - kFootDrop) foot.insert(keys[j]);
            if (foot.empty()) continue;
            for (std::size_t j = 0; j < fs.size(); ++j)
                if (foot.count(root(j))) lone.insert({fs[j].draw, fs[j].first});
        }
    }
    for (const b3asset::DrawRange& d : m.draws) {
        if (d.texture < 0 || std::size_t(d.texture) >= m.textures.size()) continue;
        const std::string& name = m.textures[std::size_t(d.texture)].name;
        // (nightlights6: a texture may have several entries, a head rect each: the one the triangle is in)
        std::vector<const NightLampName*> ls;
        for (const NightLampName& e : list) if (name == e.name) ls.push_back(&e);
        if (ls.empty()) continue;
        const int dunit = draw_unit(d);   // (nightlights5)
        const float* T = d.transform >= 0 && std::size_t(d.transform) < m.transforms.size() ? m.transforms[std::size_t(d.transform)].data() : nullptr;
        for (std::uint32_t i = d.first_index; i + 2 < d.first_index + d.index_count && i + 2 < m.indices.size(); i += 3) {
            float w[3][3], u = 0, v = 0, ulo = 1e30f, uhi = -1e30f, vlo = 1e30f, vhi = -1e30f;
            for (int c = 0; c < 3; ++c) {
                const b3asset::Vertex& vx = m.vertices[m.indices[i + std::uint32_t(c)]];
                const float* p = vx.pos;
                for (int k = 0; k < 3; ++k) w[c][k] = T ? T[k] * p[0] + T[4 + k] * p[1] + T[8 + k] * p[2] + T[12 + k] : p[k];
                u += vx.uv[0] / 3.0f;
                v += vx.uv[1] / 3.0f;
                ulo = std::min(ulo, vx.uv[0]); uhi = std::max(uhi, vx.uv[0]);
                vlo = std::min(vlo, vx.uv[1]); vhi = std::max(vhi, vx.uv[1]);
            }
            const float fu = std::floor(u), fv = std::floor(v);
            u -= fu;
            v -= fv;
            const NightLampName* l = ls.back();
            bool lamp = false;
            for (const NightLampName* e : ls)
                if (u >= e->uv[0] && u <= e->uv[2] && v >= e->uv[1] && v <= e->uv[3]) { l = e; lamp = true; break; }
            // (flathead: the square has faces of its own -- paintfit: a face that fits it, not a larger one whose middle
            // falls in it by chance)
            float edge = 0;   // (the face's longest edge: a larger face is large in the world too)
            for (int c = 0; c < 3; ++c) {
                const float* a = w[c];
                const float* b = w[(c + 1) % 3];
                edge = std::max(edge, std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2])));
            }
            const bool fits = edge < kHeadPaintFace || head_face_fits(l->uv, ulo - fu, uhi - fu, vlo - fv, vhi - fv);
            if (lamp && fits) in_square[std::size_t(l - list.data())] = true;
            if (lamp && l->kind == NightLampName::kHead && !lone.empty() && lone.count({std::size_t(&d - m.draws.data()), i})) lamp = false;
            // (painted: a painted texture's own faces glow but make no lamp -- its lamps are the painted ones, flathead's)
            const bool glow_only = lamp && l->kind == NightLampName::kHead &&
                                   (l->painted || (!addon.empty() && addon.count({std::size_t(&d - m.draws.data()), i})));
            // (painttube: a larger face's glow is the painted square's coverage below, not the face's whole box)
            if (lamp && head_cells && l->kind == NightLampName::kHead) {
                // lampsign (the owner's ask): the cells a head's face covers, kHeadCell apart, a little wider -- the emissive
                // pass lights the square there alone (Chicago's speed signs share the head's corner of the texture: the whole
                // sign one face, its middle outside the square, so no lamp and no cells there)
                float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
                for (int c = 0; c < 3; ++c)
                    for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], w[c][k]); hi[k] = std::max(hi[k], w[c][k]); }
                int a[3], b[3];
                for (int k = 0; k < 3; ++k) {
                    a[k] = int(std::floor((lo[k] - 0.03f) / kHeadCell));
                    b[k] = std::min(int(std::floor((hi[k] + 0.03f) / kHeadCell)), a[k] + 31);
                }
                std::set<std::array<int, 3>>* into = fits || !painted_cells ? head_cells : &large_box[std::size_t(l - list.data())];
                for (int x = a[0]; x <= b[0]; ++x)
                    for (int y = a[1]; y <= b[1]; ++y)
                        for (int z = a[2]; z <= b[2]; ++z) into->insert({x, y, z});
            }
            for (int c = 0; c < 3; ++c) {
                const Key key{int(std::floor(w[c][0] / kCell)), int(std::floor(w[c][2] / kCell))};
                auto g = ground.find(key);
                if (g == ground.end()) ground[key] = w[c][1];
                else g->second = std::min(g->second, w[c][1]);
                if (!lamp || glow_only) continue;
                auto it = cells.find(key);
                if (it == cells.end()) {
                    Cell nc{};
                    for (int k = 0; k < 3; ++k) nc.lo[k] = nc.hi[k] = nc.top[k] = w[c][k];
                    nc.tint = l->tint;
                    nc.kind = l->kind;
                    nc.unit = dunit;
                    it = cells.emplace(key, nc).first;
                } else {
                    Cell& cc = it->second;
                    for (int k = 0; k < 3; ++k) { cc.lo[k] = std::min(cc.lo[k], w[c][k]); cc.hi[k] = std::max(cc.hi[k], w[c][k]); }
                    if (w[c][1] > cc.top[1]) { std::memcpy(cc.top, w[c], sizeof cc.top); cc.tint = l->tint; cc.kind = l->kind; cc.unit = dunit; }
                }
                cell_pts[key].push_back(std::uint32_t(pts.size()));
                pts.push_back({w[c][0], w[c][1], w[c][2]});
            }
        }
    }
    static const float kTint[3][3] = {{1.0f, 0.62f, 0.30f}, {1.0f, 0.86f, 0.66f}, {0.85f, 0.93f, 1.0f}};
    for (auto& [key, c] : cells) {
        if (c.used) continue;
        // join neighbouring cells (flood fill): the group's bounds, its highest point, its cells
        std::vector<Key> stack{key}, group;
        c.used = true;
        Cell g = c;
        while (!stack.empty()) {
            const Key k = stack.back();
            stack.pop_back();
            group.push_back(k);
            const Cell& q = cells[k];
            for (int j = 0; j < 3; ++j) { g.lo[j] = std::min(g.lo[j], q.lo[j]); g.hi[j] = std::max(g.hi[j], q.hi[j]); }
            if (q.top[1] > g.top[1]) { std::memcpy(g.top, q.top, sizeof g.top); g.tint = q.tint; g.kind = q.kind; g.unit = q.unit; }
            for (int dx = -1; dx <= 1; ++dx)
                for (int dz = -1; dz <= 1; ++dz) {
                    auto it = cells.find({k.first + dx, k.second + dz});
                    if (it == cells.end() || it->second.used) continue;
                    it->second.used = true;
                    stack.push_back(it->first);
                }
        }
        float pos[3];
        float base[2] = {0, 0};
        bool arm = false;
        if (g.kind == NightLampName::kHead) {   // the head: its centre over x / z, just under its lowest point (the lens)
            pos[0] = 0.5f * (g.lo[0] + g.hi[0]);
            pos[1] = g.lo[1] - 0.1f;
            pos[2] = 0.5f * (g.lo[2] + g.hi[2]);
            base[0] = pos[0];
            base[1] = pos[2];
        } else {
            // the post (owner, round 3e: the light at the lens): its base is the x / z of its lowest point (the pole's
            // foot; for an arm in a group of its own, where it leaves the pole); its tip the point of its upper half
            // furthest out from the base. Out 1 m or more (an arm): the lens is the bottom of the head there (the lowest
            // point within 0.9 m of the tip, x / z its mean), 0.1 m under it. Else (a straight post, the head on top):
            // its highest point, 0.3 m down.
            float low = 1e30f;
            for (const Key& k : group)
                for (std::uint32_t pi : cell_pts[k])
                    if (pts[pi][1] < low) { low = pts[pi][1]; base[0] = pts[pi][0]; base[1] = pts[pi][2]; }
            const float mid = 0.5f * (g.lo[1] + g.hi[1]);
            float best = -1.0f, tip[3] = {g.top[0], g.top[1], g.top[2]};
            for (const Key& k : group)
                for (std::uint32_t pi : cell_pts[k]) {
                    const auto& p = pts[pi];
                    if (p[1] < mid) continue;
                    const float h = (p[0] - base[0]) * (p[0] - base[0]) + (p[2] - base[1]) * (p[2] - base[1]);
                    if (h > best + 0.01f) { best = h; tip[0] = p[0]; tip[1] = p[1]; tip[2] = p[2]; }
                }
            if (best >= 1.0f) {
                arm = true;
                // the lens's bottom: the lowest point within 1.2 m of the tip; its centre: the mean x / z of the head's
                // underside (the points within 2 m of the tip and 0.4 m of that bottom)
                float lens = 1e30f, sx = 0, sz = 0;
                int nn = 0;
                for (const Key& k : group)
                    for (std::uint32_t pi : cell_pts[k]) {
                        const auto& p = pts[pi];
                        if ((p[0] - tip[0]) * (p[0] - tip[0]) + (p[2] - tip[2]) * (p[2] - tip[2]) <= 1.44f && p[1] >= mid) lens = std::min(lens, p[1]);
                    }
                for (const Key& k : group)
                    for (std::uint32_t pi : cell_pts[k]) {
                        const auto& p = pts[pi];
                        if ((p[0] - tip[0]) * (p[0] - tip[0]) + (p[2] - tip[2]) * (p[2] - tip[2]) > 4.0f || p[1] > lens + 0.4f || p[1] < lens - 0.01f) continue;
                        sx += p[0]; sz += p[2]; ++nn;
                    }
                pos[0] = nn ? sx / float(nn) : tip[0];
                pos[1] = (nn ? lens : tip[1]) - 0.1f;
                pos[2] = nn ? sz / float(nn) : tip[2];
            } else {
                std::memcpy(pos, g.top, sizeof pos);
                pos[1] -= 0.3f;
            }
        }
        // the foot: the lowest listed point within 9 m (a cobra head hangs 4-7 m out from its pole); a lamp with none
        // 2 m or more below it (a head alone, a wall lamp) is taken as 6 m up (round 3: a small pool, gain x 0.65, so the
        // wall right under an arcade's lamps does not light up as a panel)
        float foot = pos[1] - 6.0f, lowest = 1e30f;
        const int cx = int(std::floor(pos[0] / kCell)), cz = int(std::floor(pos[2] / kCell));
        for (int dx = -6; dx <= 6; ++dx)
            for (int dz = -6; dz <= 6; ++dz) {
                auto it = ground.find({cx + dx, cz + dz});
                if (it != ground.end()) lowest = std::min(lowest, it->second);
            }
        if (lowest < pos[1] - 2.0f) foot = lowest;
        NightStreet l{};
        std::memcpy(l.pos, pos, sizeof l.pos);
        std::memcpy(l.colour, kTint[std::clamp(g.tint, 0, 2)], sizeof l.colour);
        l.height = pos[1] - foot;
        l.extent = g.hi[1] - g.lo[1];
        l.base[0] = base[0];
        l.base[1] = base[1];
        l.arm = arm;
        l.kind = std::uint8_t(g.kind);
        l.unit = g.unit;
        if (g.kind == NightLampName::kHead) {
            // nightwin2 (the owner's ask: a head marked on its texture lights down in its own shape): the head's footprint
            // seen from above -- its points' main axis over x / z, its length along it and its width across -- kept for
            // the lights file's heads (build_head_lamps: their square pool)
            double n = 0, mx = 0, mz = 0, cxx = 0, czz = 0, cxz = 0;
            for (const Key& k : group)
                for (std::uint32_t pi : cell_pts[k]) { mx += pts[pi][0]; mz += pts[pi][2]; n += 1; }
            if (n > 0) {
                mx /= n; mz /= n;
                for (const Key& k : group)
                    for (std::uint32_t pi : cell_pts[k]) {
                        const double dx = pts[pi][0] - mx, dz = pts[pi][2] - mz;
                        cxx += dx * dx; czz += dz * dz; cxz += dx * dz;
                    }
                const double ang = 0.5 * std::atan2(2.0 * cxz, cxx - czz);
                const float ax = float(std::cos(ang)), az = float(std::sin(ang));
                float a0 = 1e30f, a1 = -1e30f, b0 = 1e30f, b1 = -1e30f;
                for (const Key& k : group)
                    for (std::uint32_t pi : cell_pts[k]) {
                        const float dx = float(pts[pi][0] - mx), dz = float(pts[pi][2] - mz);
                        const float a = dx * ax + dz * az, b = -dx * az + dz * ax;
                        a0 = std::min(a0, a); a1 = std::max(a1, a); b0 = std::min(b0, b); b1 = std::max(b1, b);
                    }
                l.head_lens[0] = std::max(a1 - a0, 0.1f);
                l.head_lens[1] = std::max(b1 - b0, 0.1f);
                l.head_along[0] = ax; l.head_along[1] = 0.0f; l.head_along[2] = az;
            }
        }
        bool merged = false;
        for (NightStreet& o : night_streets) {
            const float dx = o.pos[0] - l.pos[0], dy = o.pos[1] - l.pos[1], dz = o.pos[2] - l.pos[2];
            if (dx * dx + dy * dy + dz * dz < 1.5f * 1.5f) {   // (nightfix: 3.5 m merged facing posts' arm tips)
                if (l.pos[1] > o.pos[1]) o = l;
                merged = true;
                break;
            }
        }
        if (!merged) night_streets.push_back(l);
    }
    // (owner, round 3c) an arm lamp whose pole and arm fall in two groups (the arm's cells not next to the pole's) gave
    // two lamps: the pole's at its top (the bend) and the arm's at the head. A tall group (a pole: 3 m or more high)
    // with a short one (the arm or the head) within 12 m across (motorway arms reach 7-9 m) and 2.5 m in height is the same
    // lamp: the short one stays (lamps stand 25-40 m apart)
    {
        std::vector<bool> drop(night_streets.size(), false);
        // (round 3e) a straight-post lamp (a pole top, a bend) where an arm lamp's group starts (its base within 2.5 m
        // across, 4 m in height) is that arm's pole: one light per fitting, at the arm's lens
        for (std::size_t i = 0; i < night_streets.size(); ++i) {
            const NightStreet& a = night_streets[i];
            if (a.arm) continue;
            for (const NightStreet& b : night_streets) {
                if (!b.arm) continue;
                const float dx = a.pos[0] - b.base[0], dz = a.pos[2] - b.base[1];
                if (dx * dx + dz * dz < 6.25f && std::fabs(a.pos[1] - b.pos[1]) < 4.0f) { drop[i] = true; break; }
            }
        }
        // (round 3e) a sodium street post's top (a pole top or the bend of an L-post) with an arm's lens 2-12 m out at its
        // height (3 m): the post's own pole, its light at that lens (street lamps stand 25 m or more apart; the white
        // town lamps, posts with the head on top, are left)
        for (std::size_t i = 0; i < night_streets.size(); ++i) {
            const NightStreet& a = night_streets[i];
            if (a.arm || a.kind != NightLampName::kPost || a.colour[1] >= 0.7f) continue;
            for (const NightStreet& b : night_streets) {
                if (!b.arm) continue;
                const float dx = a.pos[0] - b.pos[0], dz = a.pos[2] - b.pos[2], d2 = dx * dx + dz * dz;
                if (d2 >= 4.0f && d2 <= 144.0f && std::fabs(a.pos[1] - b.pos[1]) < 3.0f) { drop[i] = true; break; }
            }
        }
        for (std::size_t i = 0; i < night_streets.size(); ++i) {
            const NightStreet& a = night_streets[i];
            if (a.extent < 3.0f) continue;
            for (std::size_t j = 0; j < night_streets.size(); ++j) {
                const NightStreet& b = night_streets[j];
                if (j == i || b.extent >= 3.0f) continue;
                const float dx = a.pos[0] - b.pos[0], dz = a.pos[2] - b.pos[2];
                if (dx * dx + dz * dz < 144.0f && std::fabs(a.pos[1] - b.pos[1]) < 2.5f) { drop[i] = true; break; }
            }
        }
        std::size_t k = 0;
        for (std::size_t i = 0; i < night_streets.size(); ++i)
            if (!drop[i]) night_streets[k++] = night_streets[i];
        night_streets.resize(k);
    }
    // (painttube: a larger face's box stays the glow where its square gets no coverage -- a fixture head with faces of its
    // own and not lamps=painted: the look it had)
    for (const auto& [k, bx] : large_box)
        if (in_square[k] && !list[k].painted) head_cells->insert(bx.begin(), bx.end());
    if (flat_heads) {   // flathead (night_lights.h): the squares painted on larger faces
        std::vector<NightStreet> flat;
        std::map<std::string, int> rank;   // (a square's place among its texture's: the add-ons, kHeadMain on, make no lamp)
        for (std::size_t k = 0; k < list.size(); ++k) {
            const NightLampName& e = list[k];
            if (e.kind != NightLampName::kHead) continue;
            if (is_addon(e.name, rank[e.name]++) || (in_square[k] && !e.painted)) continue;
            const float cu = 0.5f * (e.uv[0] + e.uv[2]), cv = 0.5f * (e.uv[1] + e.uv[3]);
            const float hw = 0.5f * (e.uv[2] - e.uv[0]), hh = 0.5f * (e.uv[3] - e.uv[1]);
            for (const b3asset::DrawRange& d : m.draws) {
                if (d.texture < 0 || std::size_t(d.texture) >= m.textures.size() || m.textures[std::size_t(d.texture)].name != e.name) continue;
                const float* T = d.transform >= 0 && std::size_t(d.transform) < m.transforms.size() ? m.transforms[std::size_t(d.transform)].data() : nullptr;
                const int dunit = draw_unit(d);
                for (std::uint32_t i = d.first_index; i + 2 < d.first_index + d.index_count && i + 2 < m.indices.size(); i += 3) {
                    float P[3][3], U[3][2], vn[3] = {0, 0, 0};
                    for (int c = 0; c < 3; ++c) {
                        const b3asset::Vertex& vx = m.vertices[m.indices[i + std::uint32_t(c)]];
                        for (int k2 = 0; k2 < 3; ++k2) {
                            P[c][k2] = T ? T[k2] * vx.pos[0] + T[4 + k2] * vx.pos[1] + T[8 + k2] * vx.pos[2] + T[12 + k2] : vx.pos[k2];
                            vn[k2] += T ? T[k2] * vx.normal[0] + T[4 + k2] * vx.normal[1] + T[8 + k2] * vx.normal[2] : vx.normal[k2];
                        }
                        U[c][0] = vx.uv[0];
                        U[c][1] = vx.uv[1];
                    }
                    const float e1[2] = {U[1][0] - U[0][0], U[1][1] - U[0][1]}, e2[2] = {U[2][0] - U[0][0], U[2][1] - U[0][1]};
                    const float det = e1[0] * e2[1] - e1[1] * e2[0];
                    if (std::fabs(det) < 1e-9f) continue;
                    const float ulo = std::min({U[0][0], U[1][0], U[2][0]}), uhi = std::max({U[0][0], U[1][0], U[2][0]});
                    const float vlo = std::min({U[0][1], U[1][1], U[2][1]}), vhi = std::max({U[0][1], U[1][1], U[2][1]});
                    const int ku0 = int(std::floor(ulo - cu)), ku1 = int(std::ceil(uhi - cu)), kv0 = int(std::floor(vlo - cv)), kv1 = int(std::ceil(vhi - cv));
                    if ((ku1 - ku0 + 1) * (kv1 - kv0 + 1) > 256) continue;   // (a face tiled hundreds of times over: no lamps)
                    const float P1[3] = {P[1][0] - P[0][0], P[1][1] - P[0][1], P[1][2] - P[0][2]}, P2[3] = {P[2][0] - P[0][0], P[2][1] - P[0][1], P[2][2] - P[0][2]};
                    const bool large = painted_cells && !paint_face_fits(e.uv, P, U);   // (painttube: its glow the coverage below)
                    float n[3] = {P1[1] * P2[2] - P1[2] * P2[1], P1[2] * P2[0] - P1[0] * P2[2], P1[0] * P2[1] - P1[1] * P2[0]};
                    const float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                    if (!(nl > 1e-6f)) continue;
                    for (float& q : n) q /= nl;
                    // (the side it lights: a level face's lamp down; else the vertices' normals' side, if they have one)
                    if (std::fabs(n[1]) >= 0.5f) { if (n[1] > 0) for (float& q : n) q = -q; }
                    else if (n[0] * vn[0] + n[1] * vn[1] + n[2] * vn[2] < 0) for (float& q : n) q = -q;
                    // the UV -> world map of the face (its derivatives): the square's footprint on it
                    float du[3], dv[3];
                    for (int q = 0; q < 3; ++q) {
                        du[q] = (e2[1] * P1[q] - e1[1] * P2[q]) / det;
                        dv[q] = (-e2[0] * P1[q] + e1[0] * P2[q]) / det;
                    }
                    for (int ku = ku0; ku <= ku1; ++ku)
                        for (int kv = kv0; kv <= kv1; ++kv) {
                            const float pu = cu + float(ku) - U[0][0], pv = cv + float(kv) - U[0][1];
                            const float b1 = (pu * e2[1] - pv * e2[0]) / det, b2 = (e1[0] * pv - e1[1] * pu) / det;
                            if (b1 < -1e-4f || b2 < -1e-4f || b1 + b2 > 1.0001f) continue;
                            float w[3];
                            for (int q = 0; q < 3; ++q) w[q] = P[0][q] + b1 * P1[q] + b2 * P2[q];
                            bool near = false;
                            for (const NightStreet& o : flat) {
                                const float dx = o.pos[0] - n[0] * kFlatHeadOut - w[0], dy = o.pos[1] - n[1] * kFlatHeadOut - w[1], dz = o.pos[2] - n[2] * kFlatHeadOut - w[2];
                                if (dx * dx + dy * dy + dz * dz < kFlatHeadMerge * kFlatHeadMerge) { near = true; break; }
                            }
                            if (near) continue;
                            NightStreet s{};
                            for (int q = 0; q < 3; ++q) { s.pos[q] = w[q] + n[q] * kFlatHeadOut; s.dir[q] = n[q]; }
                            std::memcpy(s.colour, kTint[std::clamp(e.tint, 0, 2)], sizeof s.colour);
                            // (the foot: as a head's, the lowest listed point within 9 m 2 m or more below it, else 6 m)
                            float foot = s.pos[1] - 6.0f, lowest = 1e30f;
                            const int fx = int(std::floor(s.pos[0] / kCell)), fz = int(std::floor(s.pos[2] / kCell));
                            for (int dx = -6; dx <= 6; ++dx)
                                for (int dz = -6; dz <= 6; ++dz)
                                    if (const auto it = ground.find({fx + dx, fz + dz}); it != ground.end()) lowest = std::min(lowest, it->second);
                            if (lowest < s.pos[1] - 2.0f) foot = lowest;
                            s.height = s.pos[1] - foot;
                            s.base[0] = s.pos[0];
                            s.base[1] = s.pos[2];
                            s.kind = std::uint8_t(NightLampName::kHead);
                            s.unit = dunit;
                            float ext[3];
                            for (int q = 0; q < 3; ++q) ext[q] = std::fabs(du[q]) * hw + std::fabs(dv[q]) * hh;
                            const float lu = 2.0f * hw * std::sqrt(du[0] * du[0] + du[1] * du[1] + du[2] * du[2]);
                            const float lv = 2.0f * hh * std::sqrt(dv[0] * dv[0] + dv[1] * dv[1] + dv[2] * dv[2]);
                            s.head_lens[0] = std::max(lu, 0.1f);
                            s.head_lens[1] = std::max(lv, 0.1f);
                            const float al = std::sqrt(du[0] * du[0] + du[2] * du[2]);
                            if (al > 1e-6f) { s.head_along[0] = du[0] / al; s.head_along[1] = 0.0f; s.head_along[2] = du[2] / al; }
                            flat.push_back(s);
                            if (head_cells && !large) {   // (its glow: the square's footprint, a little wider)
                                int a[3], b[3];
                                for (int q = 0; q < 3; ++q) {
                                    a[q] = int(std::floor((w[q] - ext[q] - 0.03f) / kHeadCell));
                                    b[q] = std::min(int(std::floor((w[q] + ext[q] + 0.03f) / kHeadCell)), a[q] + 31);
                                }
                                for (int x = a[0]; x <= b[0]; ++x)
                                    for (int y = a[1]; y <= b[1]; ++y)
                                        for (int z = a[2]; z <= b[2]; ++z) head_cells->insert({x, y, z});
                            }
                        }
                }
            }
        }
        night_streets.insert(night_streets.end(), flat.begin(), flat.end());
        // painttube (night_lights.h): the glow's cells -- where each painted square shows on any face of its texture
        std::set<std::array<int, 3>>* into = painted_cells ? painted_cells : head_cells;
        const float pc = painted_cells ? kPaintCell : kHeadCell;   // (the painted cells' grid: coarser, their own keys)
        // (a point's cell and those within kPaintCellPad of it: every point of the face is that near a sample, so a cell the
        // square only clips a corner of is lit too)
        const auto put = [&](const float w[3]) {
            for (int c = 0; c < 8; ++c)
                into->insert({int(std::floor((w[0] + ((c & 1) ? kPaintCellPad : -kPaintCellPad)) / pc)),
                              int(std::floor((w[1] + ((c & 2) ? kPaintCellPad : -kPaintCellPad)) / pc)),
                              int(std::floor((w[2] + ((c & 4) ? kPaintCellPad : -kPaintCellPad)) / pc))});
        };
        std::map<std::string, int> rank2;
        for (std::size_t k = 0; into && k < list.size(); ++k) {
            const NightLampName& e = list[k];
            if (e.kind != NightLampName::kHead) continue;
            if (is_addon(e.name, rank2[e.name]++) || (in_square[k] && !e.painted)) continue;
            for (const b3asset::DrawRange& d : m.draws) {
                if (d.texture < 0 || std::size_t(d.texture) >= m.textures.size() || m.textures[std::size_t(d.texture)].name != e.name) continue;
                const float* T = d.transform >= 0 && std::size_t(d.transform) < m.transforms.size() ? m.transforms[std::size_t(d.transform)].data() : nullptr;
                for (std::uint32_t i = d.first_index; i + 2 < d.first_index + d.index_count && i + 2 < m.indices.size(); i += 3) {
                    float P[3][3], U[3][2];
                    for (int c = 0; c < 3; ++c) {
                        const b3asset::Vertex& vx = m.vertices[m.indices[i + std::uint32_t(c)]];
                        for (int q = 0; q < 3; ++q) P[c][q] = T ? T[q] * vx.pos[0] + T[4 + q] * vx.pos[1] + T[8 + q] * vx.pos[2] + T[12 + q] : vx.pos[q];
                        U[c][0] = vx.uv[0];
                        U[c][1] = vx.uv[1];
                    }
                    const float e1[2] = {U[1][0] - U[0][0], U[1][1] - U[0][1]}, e2[2] = {U[2][0] - U[0][0], U[2][1] - U[0][1]};
                    const float det = e1[0] * e2[1] - e1[1] * e2[0];
                    if (std::fabs(det) < 1e-9f) {
                        // (a face its UVs map to a line: no square on it to follow -- with its middle in the square, its box, as
                        // a fixture face's)
                        const float mu = (U[0][0] + U[1][0] + U[2][0]) / 3.0f, mv = (U[0][1] + U[1][1] + U[2][1]) / 3.0f;
                        const float fu = mu - std::floor(mu), fv = mv - std::floor(mv);
                        if (!(fu >= e.uv[0] && fu <= e.uv[2] && fv >= e.uv[1] && fv <= e.uv[3]) || paint_face_fits(e.uv, P, U)) continue;
                        int a[3], b[3];
                        for (int q = 0; q < 3; ++q) {
                            const float lo = std::min({P[0][q], P[1][q], P[2][q]}), hi = std::max({P[0][q], P[1][q], P[2][q]});
                            a[q] = int(std::floor((lo - 0.03f) / pc));
                            b[q] = std::min(int(std::floor((hi + 0.03f) / pc)), a[q] + 31);
                        }
                        for (int x = a[0]; x <= b[0]; ++x)
                            for (int y = a[1]; y <= b[1]; ++y)
                                for (int z = a[2]; z <= b[2]; ++z) into->insert({x, y, z});
                        continue;
                    }
                    const float P1[3] = {P[1][0] - P[0][0], P[1][1] - P[0][1], P[1][2] - P[0][2]}, P2[3] = {P[2][0] - P[0][0], P[2][1] - P[0][1], P[2][2] - P[0][2]};
                    float du[3], dv[3];
                    for (int q = 0; q < 3; ++q) {
                        du[q] = (e2[1] * P1[q] - e1[1] * P2[q]) / det;
                        dv[q] = (-e2[0] * P1[q] + e1[0] * P2[q]) / det;
                    }
                    const float lu = std::sqrt(du[0] * du[0] + du[1] * du[1] + du[2] * du[2]), lv = std::sqrt(dv[0] * dv[0] + dv[1] * dv[1] + dv[2] * dv[2]);
                    const float ulo = std::min({U[0][0], U[1][0], U[2][0]}), uhi = std::max({U[0][0], U[1][0], U[2][0]});
                    const float vlo = std::min({U[0][1], U[1][1], U[2][1]}), vhi = std::max({U[0][1], U[1][1], U[2][1]});
                    // (a face that fits the square, or a small one, with its middle in it: its own cells, above; a small one at the
                    // square's edge, its middle outside, has none: the square's part of it is covered here)
                    const float mu = (U[0][0] + U[1][0] + U[2][0]) / 3.0f, mv = (U[0][1] + U[1][1] + U[2][1]) / 3.0f;
                    const float fu = mu - std::floor(mu), fv = mv - std::floor(mv);
                    if (fu >= e.uv[0] && fu <= e.uv[2] && fv >= e.uv[1] && fv <= e.uv[3] && paint_face_fits(e.uv, P, U)) continue;
                    const int ku0 = int(std::floor(ulo - e.uv[2])), ku1 = int(std::ceil(uhi - e.uv[0]));
                    const int kv0 = int(std::floor(vlo - e.uv[3])), kv1 = int(std::ceil(vhi - e.uv[1]));
                    if ((ku1 - ku0 + 1) * (kv1 - kv0 + 1) > 256) continue;   // (a face tiled hundreds of times over: no lamps, no glow)
                    // (the triangle's edges too, so a sliver the grid below steps over still has its cells)
                    for (int c = 0; c < 3; ++c) {
                        const int c2 = (c + 1) % 3;
                        const float ex = P[c2][0] - P[c][0], ey = P[c2][1] - P[c][1], ez = P[c2][2] - P[c][2];
                        const int ne = std::clamp(int(std::ceil(std::sqrt(ex * ex + ey * ey + ez * ez) / kPaintCellStep)), 1, 512);
                        for (int j = 0; j <= ne; ++j) {
                            const float f = float(j) / float(ne);
                            const float u = U[c][0] + (U[c2][0] - U[c][0]) * f, v = U[c][1] + (U[c2][1] - U[c][1]) * f;
                            const float fu = u - std::floor(u), fv = v - std::floor(v);
                            if (fu < e.uv[0] || fu > e.uv[2] || fv < e.uv[1] || fv > e.uv[3]) continue;
                            const float w[3] = {P[c][0] + ex * f, P[c][1] + ey * f, P[c][2] + ez * f};
                            put(w);
                        }
                    }
                    for (int ku = ku0; ku <= ku1; ++ku)
                        for (int kv = kv0; kv <= kv1; ++kv) {
                            const float r0 = std::max(e.uv[0] + float(ku), ulo), r1 = std::min(e.uv[2] + float(ku), uhi);
                            const float s0 = std::max(e.uv[1] + float(kv), vlo), s1 = std::min(e.uv[3] + float(kv), vhi);
                            if (!(r1 > r0) || !(s1 > s0)) continue;
                            const int nu = std::clamp(int(std::ceil((r1 - r0) * lu / kPaintCellStep)), 1, 128);
                            const int nv = std::clamp(int(std::ceil((s1 - s0) * lv / kPaintCellStep)), 1, 128);
                            for (int a = 0; a <= nu; ++a)
                                for (int b = 0; b <= nv; ++b) {
                                    const float pu = r0 + (r1 - r0) * float(a) / float(nu) - U[0][0], pv = s0 + (s1 - s0) * float(b) / float(nv) - U[0][1];
                                    const float b1 = (pu * e2[1] - pv * e2[0]) / det, b2 = (e1[0] * pv - e1[1] * pu) / det;
                                    if (b1 < -1e-3f || b2 < -1e-3f || b1 + b2 > 1.001f) continue;
                                    float w[3];
                                    for (int q = 0; q < 3; ++q) w[q] = P[0][q] + b1 * P1[q] + b2 * P2[q];
                                    put(w);
                                }
                        }
                }
            }
        }
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::fprintf(stderr, "[b3night] %s %s: %zu lamps (%zu cells), %.1f ms\n", fittings_only ? "tunnel lights" : "street lights", route.c_str(),
                 night_streets.size(), cells.size(), ms);
    if (const char* e = std::getenv("B3_NIGHT_LAMPLIST"); e && *e && *e != '0')   // (diagnostics: every lamp)
        for (const NightStreet& l : night_streets)
            std::fprintf(stderr, "[b3night] lamp %.1f %.1f %.1f height %.1f extent %.1f tint %s base %.1f %.1f %s\n", double(l.pos[0]),
                         double(l.pos[1]), double(l.pos[2]), double(l.height), double(l.extent),
                         l.colour[1] < 0.7f ? "sodium" : l.colour[2] > 0.9f ? "cool" : "white", double(l.base[0]), double(l.base[1]), l.kind == NightLampName::kHead ? "head" : l.arm ? "arm" : "post");
}

// nightfix: the billboards lit by floodlights (the region's '+' fixture names). Their vertical triangles (instanced ones
// through their placement), those whose boxes touch and whose planes are parallel joined: one board each (the triangles'
// horizontal normals, sign-aligned, area-weighted); its bottom, top and extent along the plane. 1-6 fixtures (one per
// ~6 m of width) 0.3 m under the bottom edge, 2 m out on each side, each aimed at 45 % of the board's height above it (which
// face shows is the camera's business: a fixture behind the face the camera sees gives no light there, the facing term).
void build_boards(const b3asset::Model& m, const std::vector<std::string>& fixtures, const std::string& route, std::vector<NightBoard>& night_boards) {
    night_boards.clear();
    std::vector<std::string> names;
    for (const std::string& l : fixtures)
        if (!l.empty() && l.back() == '+') names.push_back(l.substr(0, l.size() - 1));
    if (names.empty()) return;
    struct Tri { float v[3][3]; float n[3]; float area; float lo[3], hi[3]; int unit; };
    std::vector<Tri> all;
    for (const b3asset::DrawRange& d : m.draws) {
        if (d.texture < 0 || std::size_t(d.texture) >= m.textures.size()) continue;
        if (std::find(names.begin(), names.end(), m.textures[std::size_t(d.texture)].name) == names.end()) continue;
        const float* T = d.transform >= 0 && std::size_t(d.transform) < m.transforms.size() ? m.transforms[std::size_t(d.transform)].data() : nullptr;
        for (std::uint32_t i = d.first_index; i + 2 < d.first_index + d.index_count && i + 2 < m.indices.size(); i += 3) {
            Tri t{};
            t.unit = draw_unit(d);
            for (int c = 0; c < 3; ++c) {
                const float* p = m.vertices[m.indices[i + std::uint32_t(c)]].pos;
                for (int k = 0; k < 3; ++k) t.v[c][k] = T ? T[k] * p[0] + T[4 + k] * p[1] + T[8 + k] * p[2] + T[12 + k] : p[k];
            }
            const float a[3] = {t.v[1][0] - t.v[0][0], t.v[1][1] - t.v[0][1], t.v[1][2] - t.v[0][2]};
            const float b[3] = {t.v[2][0] - t.v[0][0], t.v[2][1] - t.v[0][1], t.v[2][2] - t.v[0][2]};
            t.n[0] = a[1] * b[2] - a[2] * b[1]; t.n[1] = a[2] * b[0] - a[0] * b[2]; t.n[2] = a[0] * b[1] - a[1] * b[0];
            t.area = 0.5f * std::sqrt(t.n[0] * t.n[0] + t.n[1] * t.n[1] + t.n[2] * t.n[2]);
            const float hn = std::sqrt(t.n[0] * t.n[0] + t.n[2] * t.n[2]);
            if (!(t.area > 1e-2f) || !(hn > 0.9f * 2.0f * t.area)) continue;   // (vertical faces only: the board, not its walkway)
            for (int k = 0; k < 3; ++k) {
                t.lo[k] = std::min({t.v[0][k], t.v[1][k], t.v[2][k]}) - 0.3f;
                t.hi[k] = std::max({t.v[0][k], t.v[1][k], t.v[2][k]}) + 0.3f;
            }
            all.push_back(t);
        }
    }
    // boards: triangles whose boxes touch and whose planes are parallel, joined (union-find; a board is a few large
    // triangles with vertices only at its corners)
    std::vector<int> parent(all.size());
    for (std::size_t i = 0; i < all.size(); ++i) parent[i] = int(i);
    const std::function<int(int)> root = [&](int i) { while (parent[std::size_t(i)] != i) i = parent[std::size_t(i)] = parent[std::size_t(parent[std::size_t(i)])]; return i; };
    for (std::size_t i = 0; i < all.size(); ++i)
        for (std::size_t j = i + 1; j < all.size(); ++j) {
            const Tri& p = all[i];
            const Tri& q = all[j];
            bool touch = true;
            for (int k = 0; k < 3 && touch; ++k) touch = p.lo[k] <= q.hi[k] && q.lo[k] <= p.hi[k];
            if (!touch) continue;
            const float dn = (p.n[0] * q.n[0] + p.n[2] * q.n[2]) / (2.0f * p.area * 2.0f * q.area);
            if (std::fabs(dn) < 0.9f) continue;
            parent[std::size_t(root(int(i)))] = root(int(j));
        }
    std::map<int, std::vector<const Tri*>> groups;
    for (std::size_t i = 0; i < all.size(); ++i) groups[root(int(i))].push_back(&all[i]);
    for (const auto& [gid, tris] : groups) {
        (void)gid;
        // the plane: horizontal normals aligned to the largest triangle's, area-weighted
        const Tri* big = tris[0];
        for (const Tri* t : tris) if (t->area > big->area) big = t;
        float n[3] = {0, 0, 0}, c[3] = {0, 0, 0}, wsum = 0;
        for (const Tri* t : tris) {
            const float sgn = t->n[0] * big->n[0] + t->n[2] * big->n[2] < 0 ? -1.0f : 1.0f;
            n[0] += sgn * t->n[0];
            n[2] += sgn * t->n[2];
            for (int v = 0; v < 3; ++v)
                for (int k = 0; k < 3; ++k) c[k] += t->area * t->v[v][k] / 3.0f;
            wsum += t->area;
        }
        const float nl = std::sqrt(n[0] * n[0] + n[2] * n[2]);
        if (!(nl > 1e-6f) || !(wsum > 0)) continue;
        n[0] /= nl; n[2] /= nl;
        for (float& v : c) v /= wsum;
        const float tg[2] = {-n[2], n[0]};   // along the board (x, z)
        float lo = 1e30f, hi2 = -1e30f, smin = 1e30f, smax = -1e30f;
        for (const Tri* t : tris)
            for (int v = 0; v < 3; ++v) {
                lo = std::min(lo, t->v[v][1]);
                hi2 = std::max(hi2, t->v[v][1]);
                const float sv = (t->v[v][0] - c[0]) * tg[0] + (t->v[v][2] - c[2]) * tg[1];
                smin = std::min(smin, sv);
                smax = std::max(smax, sv);
            }
        const float height = hi2 - lo, width = smax - smin;
        if (height < 1.0f || width < 1.0f || height > 40.0f || width > 60.0f) continue;
        const int count = std::clamp(int(std::lround(width / 6.0f)), 1, 6);   // (one per ~6 m: the fans with dark gaps)
        for (int i = 0; i < count; ++i) {
            const float sv = smin + width * (float(i) + 0.5f) / float(count);
            for (float side : {1.0f, -1.0f}) {
                NightBoard b{};
                b.pos[0] = c[0] + tg[0] * sv + side * n[0] * 2.0f;
                b.pos[1] = lo - 0.3f;
                b.pos[2] = c[2] + tg[1] * sv + side * n[2] * 2.0f;
                const float target[3] = {c[0] + tg[0] * sv, lo + 0.45f * height, c[2] + tg[1] * sv};
                float ax[3] = {target[0] - b.pos[0], target[1] - b.pos[1], target[2] - b.pos[2]};
                const float al = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
                for (int k = 0; k < 3; ++k) b.axis[k] = ax[k] / al;
                b.normal[0] = side * n[0]; b.normal[1] = 0; b.normal[2] = side * n[2];
                b.size = height;
                b.unit = big->unit;   // (nightlights5)
                night_boards.push_back(b);
            }
        }
    }
    std::fprintf(stderr, "[b3night] billboard floodlights %s: %zu fixtures\n", route.c_str(), night_boards.size());
    if (const char* e = std::getenv("B3_NIGHT_LAMPLIST"); e && *e && *e != '0')   // (diagnostics: every fixture)
        for (const NightBoard& b : night_boards)
            std::fprintf(stderr, "[b3night] fixture %.1f %.1f %.1f normal %.2f %.2f board %.1f m\n", double(b.pos[0]), double(b.pos[1]),
                         double(b.pos[2]), double(b.normal[0]), double(b.normal[2]), double(b.size));
}

// round 3b: the neon / LED halos. Each '!' texture's lit texels (the brightest channel above 0.5) averaged into its
// colour (the brightest channel scaled to 1); its triangles' centres in 3 m cells, neighbours joined: one sign each, the
// halo at its centre, half its largest extent (0.6..4 m) across
void build_glows(const b3asset::Model& m, const std::vector<std::string>& fixtures, const std::string& route, std::vector<NightGlow>& night_glows) {
    night_glows.clear();
    std::vector<std::string> names;   // the '!' entries (exact names, or "prefix*!" families)
    for (const std::string& l : fixtures)
        if (!l.empty() && l.back() == '!') names.push_back(l);
    if (names.empty()) return;
    const auto listed = [&](const std::string& n) {
        for (const std::string& l : names)
            if (night_led_family(l, n) || (l.compare(0, l.size() - 1, n) == 0 && l.size() - 1 == n.size())) return true;
        return false;
    };
    std::map<int, std::array<float, 3>> colour;   // per texture index
    using Key = std::pair<int, int>;
    struct Cell { float lo[3], hi[3]; int tex; int unit; };
    std::map<Key, Cell> cells;
    for (const b3asset::DrawRange& d : m.draws) {
        if (d.texture < 0 || std::size_t(d.texture) >= m.textures.size()) continue;
        const b3asset::Texture& tx = m.textures[std::size_t(d.texture)];
        if (!listed(tx.name)) continue;
        if (!colour.count(d.texture)) {
            const std::vector<b3asset::Image>& lv = !tx.original.empty() ? tx.original : tx.levels;
            double acc[3] = {0, 0, 0};
            if (!lv.empty())
                for (std::size_t k = 0; k + 3 < lv[0].rgba.size(); k += 4) {
                    const std::uint8_t* p = &lv[0].rgba[k];
                    if (std::max({p[0], p[1], p[2]}) < 128) continue;
                    for (int c = 0; c < 3; ++c) acc[c] += p[c];
                }
            const double mx = std::max({acc[0], acc[1], acc[2], 1.0});
            colour[d.texture] = {float(acc[0] / mx), float(acc[1] / mx), float(acc[2] / mx)};
        }
        const float* T = d.transform >= 0 && std::size_t(d.transform) < m.transforms.size() ? m.transforms[std::size_t(d.transform)].data() : nullptr;
        for (std::uint32_t i = d.first_index; i + 2 < d.first_index + d.index_count && i + 2 < m.indices.size(); i += 3) {
            float lo[3] = {1e30f, 1e30f, 1e30f}, hi2[3] = {-1e30f, -1e30f, -1e30f}, c[3] = {0, 0, 0};
            for (int v = 0; v < 3; ++v) {
                const float* p = m.vertices[m.indices[i + std::uint32_t(v)]].pos;
                for (int k = 0; k < 3; ++k) {
                    const float w = T ? T[k] * p[0] + T[4 + k] * p[1] + T[8 + k] * p[2] + T[12 + k] : p[k];
                    lo[k] = std::min(lo[k], w); hi2[k] = std::max(hi2[k], w); c[k] += w / 3.0f;
                }
            }
            const Key key{int(std::floor(c[0] / 3.0f)), int(std::floor(c[2] / 3.0f))};
            auto it = cells.find(key);
            if (it == cells.end()) cells[key] = Cell{{lo[0], lo[1], lo[2]}, {hi2[0], hi2[1], hi2[2]}, d.texture, draw_unit(d)};
            else for (int k = 0; k < 3; ++k) { it->second.lo[k] = std::min(it->second.lo[k], lo[k]); it->second.hi[k] = std::max(it->second.hi[k], hi2[k]); }
        }
    }
    std::set<Key> used;
    for (const auto& [key, c0] : cells) {
        if (used.count(key)) continue;
        Cell g = c0;
        std::vector<Key> stack{key};
        used.insert(key);
        while (!stack.empty()) {
            const Key k = stack.back();
            stack.pop_back();
            const Cell& c = cells[k];
            for (int j = 0; j < 3; ++j) { g.lo[j] = std::min(g.lo[j], c.lo[j]); g.hi[j] = std::max(g.hi[j], c.hi[j]); }
            for (int dx = -1; dx <= 1; ++dx)
                for (int dz = -1; dz <= 1; ++dz) {
                    const Key q{k.first + dx, k.second + dz};
                    if (cells.count(q) && !used.count(q)) { used.insert(q); stack.push_back(q); }
                }
        }
        NightGlow n{};
        for (int k = 0; k < 3; ++k) n.pos[k] = 0.5f * (g.lo[k] + g.hi[k]);
        const auto& col = colour[g.tex];
        std::memcpy(n.colour, col.data(), sizeof n.colour);
        n.half = std::clamp(0.4f * std::max({g.hi[0] - g.lo[0], g.hi[1] - g.lo[1], g.hi[2] - g.lo[2]}), 0.5f, 2.5f);
        n.unit = g.unit;   // (nightlights5: the first cell's)
        night_glows.push_back(n);
    }
    std::fprintf(stderr, "[b3night] neon / LED halos %s: %zu\n", route.c_str(), night_glows.size());
}

// nightfix round 3: a facade texture's mean luminance (x 255) and its grid of windows (columns, rows: the dark runs of
// its column and row luminance profiles below their mean, 1..8 each; 4 x 4 when the texture has no RGBA level, an HD
// pack's compressed one)
std::array<std::uint8_t, 3> night_window_grid(const b3asset::Texture& tx) {
    const std::vector<b3asset::Image>& lv = !tx.original.empty() ? tx.original : tx.levels;
    if (lv.empty() || lv[0].rgba.empty() || lv[0].w < 4 || lv[0].h < 4) return {96, 4, 4};
    const b3asset::Image& im = lv[0];
    std::vector<double> col(std::size_t(im.w), 0.0), row(std::size_t(im.h), 0.0);
    double sum = 0;
    for (int y = 0; y < im.h; ++y)
        for (int x = 0; x < im.w; ++x) {
            const std::uint8_t* p = &im.rgba[(std::size_t(y) * std::size_t(im.w) + std::size_t(x)) * 4];
            const double l = (0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]) / 255.0;
            col[std::size_t(x)] += l;
            row[std::size_t(y)] += l;
            sum += l;
        }
    const auto runs = [](const std::vector<double>& v) {
        double m = 0;
        for (double x : v) m += x;
        m /= double(v.size());
        int n = 0;
        bool below = v.back() < m * 0.97;
        for (double x : v) {
            const bool b = x < m * 0.97;
            if (b && !below) ++n;
            below = b;
        }
        return std::uint8_t(std::clamp(n, 1, 8));
    };
    const double mean = sum / (double(im.w) * double(im.h));
    return {std::uint8_t(std::clamp(mean * 255.0, 8.0, 255.0)), runs(col), runs(row)};
}

// Per frame (View::night_street_frame): the nearest of `lamps` within 120 m whose pool (`range`, the fade's far
// distance, x the lamp's street_scale) is not wholly outside the view (`vp`: the frame's view_proj), at most `cap`, into
// `out`; the count
// nightlights3: a lamp's lens as half-extent vectors: u along its long side (`along`, made square to the pool's axis),
// v across it, both in the lens' plane (square to the axis)
void lens_vectors(const NightStreet& l, float u[3], float v[3]) {
    const float* d = l.dir;
    float a[3] = {l.along[0], l.along[1], l.along[2]};
    const float ad = a[0] * d[0] + a[1] * d[1] + a[2] * d[2];
    for (int k = 0; k < 3; ++k) a[k] -= ad * d[k];
    float al = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    if (!(al > 1e-4f)) {   // (along the axis: any square direction)
        a[0] = std::fabs(d[1]) < 0.9f ? 0.0f : 1.0f; a[1] = std::fabs(d[1]) < 0.9f ? 1.0f : 0.0f; a[2] = 0.0f;
        const float ad2 = a[0] * d[0] + a[1] * d[1] + a[2] * d[2];
        for (int k = 0; k < 3; ++k) a[k] -= ad2 * d[k];
        al = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    }
    for (float& x : a) x /= std::max(al, 1e-6f);
    const float b[3] = {d[1] * a[2] - d[2] * a[1], d[2] * a[0] - d[0] * a[2], d[0] * a[1] - d[1] * a[0]};
    for (int k = 0; k < 3; ++k) {
        u[k] = a[k] * 0.5f * l.lens[0];
        v[k] = b[k] * 0.5f * l.lens[1];
    }
}

int select_lamps(const std::vector<NightStreet>& lamps, const float eye[3], const float vp[16], float range, float ref_height, int cap,
                 b3gfx::FrameParams::Night::Street* out, float* cut_out, int* seen) {
    constexpr float kFar = 120.0f;
    constexpr int kRankFade = 8;   // the last 8 of 32 slots fade out by rank (MEDIUM's 8: the last 2)
    std::vector<std::pair<float, int>> cand;
    for (std::size_t i = 0; i < lamps.size(); ++i) {
        const float* p = lamps[i].pos;
        const float d2 = (p[0] - eye[0]) * (p[0] - eye[0]) + (p[1] - eye[1]) * (p[1] - eye[1]) + (p[2] - eye[2]) * (p[2] - eye[2]);
        if (d2 > kFar * kFar) continue;
        // the pool's sphere (centre half its reach below the lamp) against the frustum's side planes (clip space)
        const float r = range * street_scale(lamps[i].height, ref_height);
        const float c[3] = {p[0], p[1] - 0.5f * r, p[2]};
        float cl[4];
        for (int k = 0; k < 4; ++k) cl[k] = vp[k] * c[0] + vp[4 + k] * c[1] + vp[8 + k] * c[2] + vp[12 + k];
        const float rr = r * 1.2f;
        if (cl[3] < -rr || cl[0] < -cl[3] - rr * 2.0f || cl[0] > cl[3] + rr * 2.0f || cl[1] < -cl[3] - rr * 2.0f || cl[1] > cl[3] + rr * 2.0f) continue;
        cand.emplace_back(d2, int(i));
    }
    std::sort(cand.begin(), cand.end());
    const int k = std::min(cap, int(cand.size()));
    const float cut = int(cand.size()) > cap ? std::sqrt(cand[std::size_t(cap)].first) : kFar;
    for (int i = 0; i < k; ++i) {
        const NightStreet& l = lamps[std::size_t(cand[std::size_t(i)].second)];
        b3gfx::FrameParams::Night::Street& s = out[i];
        std::memcpy(s.pos, l.pos, sizeof l.pos);
        std::memcpy(s.colour, l.colour, sizeof l.colour);
        const float d = std::sqrt(cand[std::size_t(i)].first), u = std::clamp((d - 0.8f * cut) / (0.2f * cut), 0.0f, 1.0f);
        // and by rank over the last kRankFade slots: a lamp turning into the view nearer than the rest shifts every rank
        // by one, so the lamp leaving the cap was already at 0 and the ones before it step by 1 / kRankFade
        const int fade = std::min(kRankFade, cap / 4);
        const float rk = fade > 0 ? std::clamp(float(cap - 1 - i) / float(fade), 0.0f, 1.0f) : 1.0f;
        // (round 3: a low lamp lights its pool less brightly than a tall one, x 0.6..1 by height: gain 4 on 6 m town lamps
        // over snow was a white-out)
        s.gain = (1.0f - u * u * (3.0f - 2.0f * u)) * rk * std::clamp(0.35f + l.height / 20.0f, 0.6f, 1.0f) * l.gain;   // (x 1: as before)
        s.scale = street_scale(l.height, ref_height) * l.scale;
        std::memcpy(s.dir, l.dir, sizeof s.dir);   // nightlights2: the pool's axis and cone (the lights file's)
        if (l.lens[0] > 0.0f || l.lens[1] > 0.0f) lens_vectors(l, s.lens_u, s.lens_v);   // nightlights3: its lens
        s.square = l.square;   // nightwin2: a lights file's head: its pool square, the lens' shape
        if (l.cone[1] > 0.0f) {
            s.cone[0] = std::cos(l.cone[0] * 0.017453293f);
            s.cone[1] = std::cos(l.cone[1] * 0.017453293f);
        }
    }
    if (cut_out) *cut_out = cut;
    if (seen) *seen = int(cand.size());
    return k;
}

// Per frame (View::night_board_frame): the nearest of the floodlights within 300 m on the camera's side of their board
// whose reach is not wholly outside the view, at most `cap`, into `out`; the count
int select_boards(const std::vector<NightBoard>& night_boards, const float eye[3], const float vp[16], int cap,
                  b3gfx::FrameParams::Night::Board* out) {
    constexpr float kFar = 300.0f;   // (round 3d: 150 -> 300 m: a big board reads from mid distance)
    std::vector<std::pair<float, int>> cand;
    for (std::size_t i = 0; i < night_boards.size(); ++i) {
        const NightBoard& b = night_boards[i];
        const float e[3] = {eye[0] - b.pos[0], eye[1] - b.pos[1], eye[2] - b.pos[2]};
        if (!b.manual && e[0] * b.normal[0] + e[2] * b.normal[2] <= 0.0f) continue;   // (the file's own: one fixture, no side to choose)
        const float d2 = e[0] * e[0] + e[1] * e[1] + e[2] * e[2];
        if (d2 > kFar * kFar) continue;
        const float r = 1.5f * b.size;
        const float c[3] = {b.pos[0], b.pos[1] + 0.5f * b.size, b.pos[2]};
        float cl[4];
        for (int k = 0; k < 4; ++k) cl[k] = vp[k] * c[0] + vp[4 + k] * c[1] + vp[8 + k] * c[2] + vp[12 + k];
        if (cl[3] < -r || cl[0] < -cl[3] - r * 2.0f || cl[0] > cl[3] + r * 2.0f || cl[1] < -cl[3] - r * 2.0f || cl[1] > cl[3] + r * 2.0f) continue;
        cand.emplace_back(d2, int(i));
    }
    std::sort(cand.begin(), cand.end());
    const int k = std::min(cap, int(cand.size()));
    const float cut = int(cand.size()) > cap ? std::sqrt(cand[std::size_t(cap)].first) : kFar;
    for (int i = 0; i < k; ++i) {
        const NightBoard& b = night_boards[std::size_t(cand[std::size_t(i)].second)];
        b3gfx::FrameParams::Night::Board& o = out[i];
        std::memcpy(o.pos, b.pos, sizeof o.pos);
        std::memcpy(o.axis, b.axis, sizeof o.axis);
        o.size = b.size;
        const float d = std::sqrt(cand[std::size_t(i)].first), u = std::clamp((d - 0.8f * cut) / (0.2f * cut), 0.0f, 1.0f);
        const float rk = std::clamp(float(cap - 1 - i) / 4.0f, 0.0f, 1.0f);
        o.gain = (1.0f - u * u * (3.0f - 2.0f * u)) * rk * b.gain;
        if (b.cone[1] > 0.0f) {   // nightlights2: the lights file's cone and tint
            o.cone[0] = std::cos(b.cone[0] * 0.017453293f);
            o.cone[1] = std::cos(b.cone[1] * 0.017453293f);
        }
        std::memcpy(o.colour, b.colour, sizeof o.colour);
    }
    return k;
}

void lamp_coronas(const Camera& cam, const float lamp_corona[3], const std::vector<NightStreet>* day_fittings, const std::vector<NightStreet>& night_streets,
                  const std::vector<NightGlow>& night_glows, const std::vector<NightBoard>& night_boards, std::vector<CoronaQuad>& quads,
                  const std::vector<NightStrip>* strips, const std::vector<NightRect>* rects, const std::vector<float>* unit_alpha, float far,
                  const FarGlow* far_glow) {
    static const FarGlow kDefaultFar;
    const FarGlow& fg = far_glow ? *far_glow : kDefaultFar;
    // nightlights5: a light's share by its unit (drawn, faded in; 1 without the gate) and the distance fade past 300 m
    const auto ua = [&](int unit) {
        if (!unit_alpha || unit < 0) return 1.0f;
        return std::size_t(unit) < unit_alpha->size() ? (*unit_alpha)[std::size_t(unit)] : 0.0f;
    };
    const auto dist_fade = [&](float w) {
        return w < 80.0f ? 1.0f : w <= 300.0f ? 1.0f - fg.drop * std::min((w - 80.0f) / 220.0f, 1.0f)
                                              : fg.level - fg.drop_far * std::min((w - 300.0f) / std::max(far - 300.0f, 1.0f), 1.0f);
    };
    const bool day = day_fittings != nullptr;
    // $B3_NIGHT_LAMPMARK=1 (diagnostics): the lamps as small magenta markers, nothing else of the coronas
    static const bool mark = [] { const char* e = std::getenv("B3_NIGHT_LAMPMARK"); return e && *e && *e != '0'; }();
    if (!(cam.half_w > 0) || !(cam.half_h > 0)) return;
    const float* P = cam.m.r[3];
    const float rl = std::sqrt(cam.m.r[0][0] * cam.m.r[0][0] + cam.m.r[0][1] * cam.m.r[0][1] + cam.m.r[0][2] * cam.m.r[0][2]);
    const float ul = std::sqrt(cam.m.r[1][0] * cam.m.r[1][0] + cam.m.r[1][1] * cam.m.r[1][1] + cam.m.r[1][2] * cam.m.r[1][2]);
    if (!(rl > 0) || !(ul > 0)) return;
    const float gain = lamp_corona[0], base = lamp_corona[1], minfrac = lamp_corona[2];
    if (!(gain > 0)) return;
    const auto add = [&](const float pos[3], const float col[3], float half, float g) {
        const float d[3] = {pos[0] - P[0], pos[1] - P[1], pos[2] - P[2]};
        const float w = d[0] * cam.m.r[2][0] + d[1] * cam.m.r[2][1] + d[2] * cam.m.r[2][2];
        if (!(w > cam.znear + 1.0f) || w > far) return;
        const float xs = -(d[0] * cam.m.r[0][0] + d[1] * cam.m.r[0][1] + d[2] * cam.m.r[0][2]) / rl / w / cam.half_w;
        const float ys = (d[0] * cam.m.r[1][0] + d[1] * cam.m.r[1][1] + d[2] * cam.m.r[1][2]) / ul / w / cam.half_h;
        const float h = std::max(half, w * cam.half_w * (mark ? 0.0035f : minfrac));
        // (nightlights2: culled by the glow's whole extent on screen, half again for its bloom, not by its centre: a big
        // glow just off the edge still blooms in, and none pops at the edge)
        if (std::fabs(xs) > 1.15f + 1.5f * h / (w * cam.half_w) || std::fabs(ys) > 1.15f + 1.5f * h / (w * cam.half_h)) return;
        const float fade = dist_fade(w);
        CoronaQuad q;
        for (int l = 0; l < 3; ++l) q.rgb[l] = std::uint8_t(std::clamp(col[l] * gain * g * fade, 0.0f, 255.0f));
        const float pulled = std::max(w - 1.0f, cam.znear * 1.01f), k = pulled / w;
        float ctr[3], R[3], U[3];
        for (int l = 0; l < 3; ++l) {
            ctr[l] = P[l] + d[l] * k;
            R[l] = -cam.m.r[0][l] / rl * h * k;
            U[l] = cam.m.r[1][l] / ul * h * k;
        }
        for (int l = 0; l < 3; ++l) {
            q.corner[0][l] = ctr[l] - R[l] + U[l];
            q.corner[1][l] = ctr[l] + R[l] + U[l];
            q.corner[2][l] = ctr[l] + R[l] - U[l];
            q.corner[3][l] = ctr[l] - R[l] - U[l];
        }
        q.depth = w;
        quads.push_back(q);
    };
    if (day) {   // TUNNEL LIGHTS by day (§35.4): the fittings' halos only, small and at 22 % (the tunnel is lit)
        for (const NightStreet& l : *day_fittings) add(l.pos, l.colour, 0.3f * base, 0.22f);
        return;
    }
    if (mark) {   // (diagnostics: a small magenta marker at each lamp instead of its corona, to check the place)
        // magenta an arm's lens, cyan a straight post's top, yellow an atlas head
        static const float kMark[3][3] = {{1.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 0.0f}};
        for (const NightStreet& l : night_streets) add(l.pos, kMark[l.kind == NightLampName::kHead ? 2 : l.arm ? 0 : 1], 0.25f, 1.6f);
        return;
    }
    // (a low town or gas lamp: a smaller, dimmer corona than a 17 m motorway head)
    // nightlights3: a world quad (a lens, a panel, a tube), its corners c +- u +- v pulled `pull` m towards the eye (off
    // its own geometry for the Z test), faded with distance as the coronas are; culled by its extent
    const auto quad = [&](const float c[3], const float u[3], const float v[3], const float col[3], float g, float pull) {
        const float d[3] = {c[0] - P[0], c[1] - P[1], c[2] - P[2]};
        const float w = d[0] * cam.m.r[2][0] + d[1] * cam.m.r[2][1] + d[2] * cam.m.r[2][2];
        const float ext = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]) + std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (!(w + ext > cam.znear + 0.5f) || w - ext > far) return;
        const float wd = std::max(w, cam.znear + 0.5f);
        const float xs = -(d[0] * cam.m.r[0][0] + d[1] * cam.m.r[0][1] + d[2] * cam.m.r[0][2]) / rl / wd / cam.half_w;
        const float ys = (d[0] * cam.m.r[1][0] + d[1] * cam.m.r[1][1] + d[2] * cam.m.r[1][2]) / ul / wd / cam.half_h;
        if (std::fabs(xs) > 1.15f + 1.5f * ext / (wd * cam.half_w) || std::fabs(ys) > 1.15f + 1.5f * ext / (wd * cam.half_h)) return;
        const float fade = dist_fade(w);
        CoronaQuad q;
        for (int l = 0; l < 3; ++l) q.rgb[l] = std::uint8_t(std::clamp(col[l] * gain * g * fade, 0.0f, 255.0f));
        const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        const float k = dl > 1e-3f ? pull / dl : 0.0f;
        for (int l = 0; l < 3; ++l) {
            const float cc = c[l] - d[l] * k;
            q.corner[0][l] = cc - u[l] + v[l];
            q.corner[1][l] = cc + u[l] + v[l];
            q.corner[2][l] = cc + u[l] - v[l];
            q.corner[3][l] = cc - u[l] - v[l];
        }
        q.depth = w;
        quads.push_back(q);
    };
    for (const NightStreet& l : night_streets) {
        if (!l.glow) continue;   // (nightlights6: a beam head: no glow sprite)
        const float a = ua(l.unit);
        if (!(a > 0.0f)) continue;
        const float g = std::clamp(0.45f + l.height / 20.0f, 0.6f, 1.0f) * l.gain * a;
        if (l.lens[0] > 0.0f || l.lens[1] > 0.0f) {   // nightlights3: a rectangular head glows as its lens, with a small halo
            float u[3], v[3];
            lens_vectors(l, u, v);
            for (int k = 0; k < 3; ++k) { u[k] *= 1.3f; v[k] *= 1.6f; }   // (the glow a little past the lens)
            quad(l.pos, u, v, l.colour, 1.3f * g, 0.05f);
            add(l.pos, l.colour, 0.45f * base * std::clamp(l.height / 14.0f, 0.3f, 1.0f), 0.5f * g);
            continue;
        }
        add(l.pos, l.colour, base * std::clamp(l.height / 14.0f, 0.3f, 1.0f), g);
    }
    for (const NightGlow& g : night_glows) {
        const float a = ua(g.unit);
        if (a > 0.0f) add(g.pos, g.colour, g.half, 0.22f * g.gain * a);
    }   // round 3b: the neon / LED halos (soft)
    static const float kFlood[3] = {1.0f, 0.93f, 0.8f};
    for (const NightBoard& b : night_boards) {   // the fixtures on the camera's side of their board
        const float e[3] = {P[0] - b.pos[0], P[1] - b.pos[1], P[2] - b.pos[2]};
        const float a = ua(b.unit);
        if (a > 0.0f && (b.manual || e[0] * b.normal[0] + e[2] * b.normal[2] > 0.0f))
            add(b.pos, b.colour[0] < 0.0f ? kFlood : b.colour, 0.55f * base, 0.8f * b.gain * a);
    }
    // nightlights3: the long lights' fixtures glow as what they are: a strip as a thin tube turned to the camera around
    // its axis, a rect as its panel (each with a soft halo for the bloom)
    if (strips)
        for (const NightStrip& t : *strips) {
            const float c[3] = {0.5f * (t.a[0] + t.b[0]), 0.5f * (t.a[1] + t.b[1]), 0.5f * (t.a[2] + t.b[2])};
            const float u[3] = {0.5f * (t.b[0] - t.a[0]), 0.5f * (t.b[1] - t.a[1]), 0.5f * (t.b[2] - t.a[2])};
            const float e[3] = {P[0] - c[0], P[1] - c[1], P[2] - c[2]};
            float v[3] = {u[1] * e[2] - u[2] * e[1], u[2] * e[0] - u[0] * e[2], u[0] * e[1] - u[1] * e[0]};
            const float vl = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (!(vl > 1e-6f)) continue;
            for (float& x : v) x *= 0.12f / vl;   // (a tube 0.24 m wide with its glow)
            const float a = ua(t.unit);
            if (!(a > 0.0f)) continue;
            quad(c, u, v, t.colour, 1.4f * t.gain * a, 0.05f);
            add(c, t.colour, 0.3f * base, 0.25f * t.gain * a);
        }
    if (rects)
        for (const NightRect& r : *rects) {
            float u[3], v[3];
            for (int k = 0; k < 3; ++k) { u[k] = 1.15f * r.u[k]; v[k] = 1.15f * r.v[k]; }
            float c[3];
            for (int k = 0; k < 3; ++k) c[k] = r.c[k] + r.face[k] * 0.02f;
            const float a = ua(r.unit);
            if (a > 0.0f) quad(c, u, v, r.colour, 1.0f * r.gain * a, 0.0f);
        }
}

std::uint8_t night_fixture_mode(const std::vector<std::string>& list, const std::string& name) {
    std::uint8_t mode = 0;
    for (const std::string& l : list)
        if (l == name) mode = 1;
        else if (night_led_family(l, name)) mode = 6;   // round 3b: an LED family ("prefix*!")
        else if (!l.empty() && std::strchr("*+^%!~", l.back()) && l.compare(0, l.size() - 1, name) == 0 && l.size() - 1 == name.size())
            mode = l.back() == '*' ? 2 : l.back() == '+' ? 3 : l.back() == '^' ? 5 : l.back() == '%' ? 4 : l.back() == '!' ? 6 : 7;
    return mode;
}

// ---- nightlights2: the lights file over what was found -------------------------------------------------------------

namespace {

float dist2(const float* a, const float* b) {
    const float d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
    return d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
}

// the light nearest `at` within kMatchRadius among `pos0` (the lights' places as they were before this file's lines:
// a line's earlier move does not change what a later line matches; -1: none)
int nearest(const std::vector<std::array<float, 3>>& pos0, const float at[3]) {
    int best = -1;
    float bd = kMatchRadius * kMatchRadius;
    for (std::size_t i = 0; i < pos0.size(); ++i) {
        const float d = dist2(pos0[i].data(), at);
        if (d <= bd) { bd = d; best = int(i); }
    }
    return best;
}
template <class T>
std::vector<std::array<float, 3>> places(const std::vector<T>& v) {
    std::vector<std::array<float, 3>> out(v.size());
    for (std::size_t i = 0; i < v.size(); ++i) out[i] = {v[i].pos[0], v[i].pos[1], v[i].pos[2]};
    return out;
}

template <class T>
void erase_gone(std::vector<T>& v, const std::vector<bool>& gone) {
    std::size_t k = 0;
    for (std::size_t i = 0; i < v.size(); ++i)
        if (!gone[i]) v[k++] = v[i];
    v.resize(k);
}

// a floodlight's board side: against its aim, level (the camera-side choice of select_boards and the coronas)
void flood_normal(NightBoard& b) {
    const float h = std::sqrt(b.axis[0] * b.axis[0] + b.axis[2] * b.axis[2]);
    if (h > 1e-4f) { b.normal[0] = -b.axis[0] / h; b.normal[1] = 0; b.normal[2] = -b.axis[2] / h; }
}

bool for_version(const LightLine& l, const std::string& version) { return l.only.empty() || l.only == version; }

}  // namespace

void apply_lights(const LightsFile& f, const std::string& version, std::vector<NightStreet>& lamps, std::vector<NightBoard>& boards,
                  std::vector<NightGlow>& glows, std::vector<NightStrip>& strips, std::vector<NightRect>& rects, LightsApplied* report) {
    LightsApplied r;
    std::vector<bool> lgone(lamps.size(), false), bgone(boards.size(), false), ggone(glows.size(), false);
    // the changes and removals, on the lights there before this file (found, or added by an earlier file: the shipped
    // one, a mod's), matched where they were before any of its lines ran, each light by one line at most
    const std::vector<std::array<float, 3>> lp0 = places(lamps), bp0 = places(boards), gp0 = places(glows);
    std::vector<bool> lclaim(lamps.size(), false), bclaim(boards.size(), false), gclaim(glows.size(), false);
    int stale_count = 0;
    // nightlights6: `generated off` -- the lights the port found (not a file's: manual) of those kinds, gone
    for (const LightLine& l : f.lines) {
        if (l.op != LightLine::kGenerated || !for_version(l, version)) continue;
        int n = 0;
        if (l.gen_off & LightLine::kGenLamps)
            for (std::size_t k = 0; k < lamps.size(); ++k) if (!lamps[k].manual && !lgone[k]) { lgone[k] = true; ++n; }
        if (l.gen_off & LightLine::kGenFloods)
            for (std::size_t k = 0; k < boards.size(); ++k) if (!boards[k].manual && !bgone[k]) { bgone[k] = true; ++n; }
        if (l.gen_off & LightLine::kGenHalos)
            for (std::size_t k = 0; k < glows.size(); ++k) if (!glows[k].manual && !ggone[k]) { ggone[k] = true; ++n; }
        r.generated_off += n;
    }
    for (const LightLine& l : f.lines) {
        if (l.op != LightLine::kChange && l.op != LightLine::kRemove) continue;
        if (!for_version(l, version)) continue;
        int i = -1;
        std::vector<bool>* claim = nullptr;
        if (l.kind == LightLine::kLamp) { i = nearest(lp0, l.at); claim = &lclaim; }
        else if (l.kind == LightLine::kFlood) { i = nearest(bp0, l.at); claim = &bclaim; }
        else if (l.kind == LightLine::kGlow) { i = nearest(gp0, l.at); claim = &gclaim; }
        const bool twice = i >= 0 && (*claim)[std::size_t(i)];
        // (Fable's review: a found light this file's `generated off` removed -- only that marks a light gone before this
        //  loop -- is not changed or removed again: the line said so as stale, not counted as done)
        const bool off = i >= 0 && !twice && (l.kind == LightLine::kLamp ? lgone : l.kind == LightLine::kFlood ? bgone : ggone)[std::size_t(i)];
        if (i < 0 || twice || off) {
            char b[200];
            std::snprintf(b, sizeof b, "line %d: %s %s @%.2f,%.2f,%.2f: %s", l.line, l.op == LightLine::kChange ? "change" : "remove",
                          kind_name(l.kind), double(l.at[0]), double(l.at[1]), double(l.at[2]),
                          twice ? "that light has an earlier line of this file" : off ? "generated lights are off" : "no such light here");
            if (++stale_count <= kMaxErrors) r.stale.push_back(b + (l.label.empty() ? std::string() : " (" + l.label + ")"));
            continue;
        }
        (*claim)[std::size_t(i)] = true;
        const std::size_t k = std::size_t(i);
        if (l.op == LightLine::kRemove) {
            (l.kind == LightLine::kLamp ? lgone : l.kind == LightLine::kFlood ? bgone : ggone)[k] = true;
            ++r.removed;
            continue;
        }
        ++r.changed;
        if (l.kind == LightLine::kLamp) {
            NightStreet& o = lamps[k];
            if (l.has & LightLine::kPos) std::memcpy(o.pos, l.pos, sizeof o.pos);
            if (l.has & LightLine::kHeight) o.height = l.height;
            if (l.has & LightLine::kColour) std::memcpy(o.colour, l.colour, sizeof o.colour);
            if (l.has & LightLine::kGain) o.gain = l.gain;
            if (l.has & LightLine::kScale) o.scale = l.scale;
            if (l.has & LightLine::kDir) std::memcpy(o.dir, l.dir, sizeof o.dir);
            if (l.has & LightLine::kCone) std::memcpy(o.cone, l.cone, sizeof o.cone);
            if (l.has & LightLine::kLens) std::memcpy(o.lens, l.lens, sizeof o.lens);
            if (l.has & LightLine::kAlong) std::memcpy(o.along, l.along, sizeof o.along);
        } else if (l.kind == LightLine::kFlood) {
            NightBoard& o = boards[k];
            if (l.has & LightLine::kPos) std::memcpy(o.pos, l.pos, sizeof o.pos);
            if (l.has & LightLine::kDir) { std::memcpy(o.axis, l.dir, sizeof o.axis); flood_normal(o); }
            if (l.has & LightLine::kSize) o.size = l.size;
            if (l.has & LightLine::kColour) std::memcpy(o.colour, l.colour, sizeof o.colour);
            if (l.has & LightLine::kGain) o.gain = l.gain;
            if (l.has & LightLine::kCone) std::memcpy(o.cone, l.cone, sizeof o.cone);
        } else {
            NightGlow& o = glows[k];
            if (l.has & LightLine::kPos) std::memcpy(o.pos, l.pos, sizeof o.pos);
            if (l.has & LightLine::kColour) std::memcpy(o.colour, l.colour, sizeof o.colour);
            if (l.has & LightLine::kHalf) o.half = l.half;
            if (l.has & LightLine::kGain) o.gain = l.gain;
        }
    }
    erase_gone(lamps, lgone);
    erase_gone(boards, bgone);
    erase_gone(glows, ggone);
    // the file's own lights
    static const float kWhite[3] = {1.0f, 0.86f, 0.66f};
    for (const LightLine& l : f.lines) {
        if (l.op != LightLine::kAdd || !for_version(l, version)) continue;
        const float* col = (l.has & LightLine::kColour) ? l.colour : kWhite;
        ++r.added;
        switch (l.kind) {
        case LightLine::kLamp: {
            NightStreet o{};
            std::memcpy(o.pos, l.pos, sizeof o.pos);
            std::memcpy(o.colour, col, sizeof o.colour);
            o.height = (l.has & LightLine::kHeight) ? l.height : 6.0f;   // (a wall lamp's: the editor sets it from the ground)
            o.base[0] = l.pos[0];
            o.base[1] = l.pos[2];
            o.kind = NightLampName::kPost;
            o.gain = l.gain;
            o.scale = l.scale;
            std::memcpy(o.dir, l.dir, sizeof o.dir);
            if (l.has & LightLine::kCone) std::memcpy(o.cone, l.cone, sizeof o.cone);
            if (l.has & LightLine::kLens) std::memcpy(o.lens, l.lens, sizeof o.lens);
            std::memcpy(o.along, l.along, sizeof o.along);
            o.manual = true;
            lamps.push_back(o);
            break;
        }
        case LightLine::kFlood: {
            NightBoard o{};
            std::memcpy(o.pos, l.pos, sizeof o.pos);
            std::memcpy(o.axis, l.dir, sizeof o.axis);
            flood_normal(o);
            o.size = (l.has & LightLine::kSize) ? l.size : 6.0f;
            if (l.has & LightLine::kColour) std::memcpy(o.colour, l.colour, sizeof o.colour);
            o.gain = l.gain;
            if (l.has & LightLine::kCone) std::memcpy(o.cone, l.cone, sizeof o.cone);
            o.manual = true;
            boards.push_back(o);
            break;
        }
        case LightLine::kGlow: {
            NightGlow o{};
            std::memcpy(o.pos, l.pos, sizeof o.pos);
            static const float kNeon[3] = {1, 1, 1};
            std::memcpy(o.colour, (l.has & LightLine::kColour) ? l.colour : kNeon, sizeof o.colour);
            o.half = (l.has & LightLine::kHalf) ? l.half : 1.0f;
            o.gain = l.gain;
            o.manual = true;
            glows.push_back(o);
            break;
        }
        case LightLine::kStrip: {
            NightStrip o{};
            std::memcpy(o.a, l.a, sizeof o.a);
            std::memcpy(o.b, l.b, sizeof o.b);
            std::memcpy(o.face, l.face, sizeof o.face);
            std::memcpy(o.colour, col, sizeof o.colour);
            o.gain = l.gain;
            o.range = (l.has & LightLine::kRange) ? l.range : 6.0f;
            strips.push_back(o);
            break;
        }
        case LightLine::kRect: {
            NightRect o{};
            std::memcpy(o.c, l.pos, sizeof o.c);
            std::memcpy(o.u, l.u, sizeof o.u);
            std::memcpy(o.v, l.v, sizeof o.v);
            if (l.has & LightLine::kFace) std::memcpy(o.face, l.face, sizeof o.face);
            else {   // the side of u x v
                float n[3] = {l.u[1] * l.v[2] - l.u[2] * l.v[1], l.u[2] * l.v[0] - l.u[0] * l.v[2], l.u[0] * l.v[1] - l.u[1] * l.v[0]};
                const float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                for (int k = 0; k < 3; ++k) o.face[k] = nl > 1e-6f ? n[k] / nl : (k == 1 ? -1.0f : 0.0f);
            }
            std::memcpy(o.colour, col, sizeof o.colour);
            o.gain = l.gain;
            o.range = (l.has & LightLine::kRange) ? l.range : 6.0f;
            rects.push_back(o);
            break;
        }
        }
    }
    if (stale_count > kMaxErrors) r.stale.push_back("and " + std::to_string(stale_count - kMaxErrors) + " more lines matching no light");
    // (Fable: a ceiling across the layers -- after each, a kind's lights at most kMaxLightsPerKind, the rest left out)
    const auto cap = [&](auto& v, const char* what) {
        if (v.size() <= kMaxLightsPerKind) return;
        r.notes.push_back("more than " + std::to_string(kMaxLightsPerKind) + " " + what + ": the rest left out");
        v.resize(kMaxLightsPerKind);
    };
    cap(lamps, "lamps");
    cap(boards, "floodlights");
    cap(glows, "halos");
    cap(strips, "strips");
    cap(rects, "rects");
    if (report) *report = r;
}

int apply_fixture_lines(const LightsFile& f, const std::string& version, std::vector<std::string>& fixtures) {
    int n = 0;
    for (const LightLine& l : f.lines) {
        if (l.op != LightLine::kTexture || !for_version(l, version)) continue;
        if (l.fixture == "default") { ++n; continue; }   // (nightlights6: its kind as the table has it; the line sets its looks)
        // the table's entries for this name (any kind) out, then this one in
        fixtures.erase(std::remove_if(fixtures.begin(), fixtures.end(),
                                      [&](const std::string& e) {
                                          if (e == l.texture) return true;
                                          return !e.empty() && std::strchr("*+^%!~", e.back()) && e.compare(0, e.size() - 1, l.texture) == 0 &&
                                                 e.size() - 1 == l.texture.size();
                                      }),
                       fixtures.end());
        if (l.fixture != "none") {
            const int sfx = fixture_suffix(l.fixture);
            fixtures.push_back(sfx > 0 ? l.texture + char(sfx) : l.texture);
        }
        ++n;
    }
    return n;
}

namespace {
std::mutex g_mod_lights_m;
std::vector<std::string> g_mod_lights;
}  // namespace

void set_mod_lights_folders(std::vector<std::string> folders) {
    std::lock_guard<std::mutex> lk(g_mod_lights_m);
    g_mod_lights = std::move(folders);
}

bool read_text(const std::string& path, std::string& out, std::string* why, std::uintmax_t max) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto size = fs::file_size(b3io::u8path(path), ec);
    if (ec) { if (why) *why = "cannot read it"; return false; }
    if (size > max) {   // (a mod's file is not trusted)
        if (why) *why = "larger than " + std::to_string(max / 1024) + " KB: not read";
        return false;
    }
    std::ifstream in(b3io::u8path(path), std::ios::binary);
    if (!in) { if (why) *why = "cannot read it"; return false; }
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

std::vector<std::string> find_lights_files(const std::string& route) {
    namespace fs = std::filesystem;
    std::vector<std::string> out;
    if (const char* e = std::getenv("B3_NIGHT_LIGHT_FILES"); e && *e == '0') return out;
    const std::string rel = place_file(route);
    if (rel.empty()) return out;
    // the layers, the lowest first: the port's own, the mods (the lowest priority first: a higher one goes over it), the
    // player's own, then $B3_NIGHT_LIGHT_FILES_DIR
    std::vector<fs::path> dirs;
    dirs.push_back(b3io::exe_dir() / "lights");
#ifdef __APPLE__
    dirs.push_back(b3io::exe_dir().parent_path() / "Resources" / "lights");   // (the app bundle: Contents/MacOS -> Resources)
#endif
    {
        std::lock_guard<std::mutex> lk(g_mod_lights_m);
        for (auto it = g_mod_lights.rbegin(); it != g_mod_lights.rend(); ++it) dirs.push_back(b3io::u8path(*it));
    }
    dirs.push_back(b3io::user_dir() / "lights");
    if (const char* e = std::getenv("B3_NIGHT_LIGHT_FILES_DIR"); e && *e) dirs.push_back(b3io::u8path(e));
    std::error_code ec;
    for (const fs::path& d : dirs) {
        const fs::path p = d / b3io::u8path(rel);
        if (fs::is_regular_file(p, ec)) {
            const std::string s = b3io::u8string(p);
            if (std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
        }
    }
    return out;
}

std::vector<LightsLayer> read_lights_layers(const std::string& route, std::vector<std::string>* log) {
    std::vector<LightsLayer> out;
    for (const std::string& path : find_lights_files(route)) {
        std::string text, why;
        LightsLayer l;
        l.path = path;
        if (!read_text(path, text, &why)) { if (log) log->push_back("lights file " + path + ": " + why); continue; }
        if (!parse_lights(text, l.file)) { if (log) log->push_back("lights file " + path + ": not a lights file"); continue; }
        if (log) for (const std::string& e : l.file.errors) log->push_back("lights file " + path + ": " + e);
        out.push_back(std::move(l));
    }
    return out;
}

std::string user_lights_file(const std::string& route) {
    const std::string rel = place_file(route);
    if (rel.empty()) return {};
    return b3io::u8string(b3io::user_dir() / "lights" / b3io::u8path(rel));
}

// nightlights2: the long lights near the camera (within 120 m of their nearest point, their reach not wholly outside the
// view), nearest first, at most `cap`, into `out` (a strip as a rect with no width); faded out from 80 % of 120 m
int select_areas(const std::vector<NightStrip>& strips, const std::vector<NightRect>& rects, const float eye[3], const float vp[16], int cap,
                 b3gfx::FrameParams::Night::Area* out) {
    if (cap <= 0 || (strips.empty() && rects.empty())) return 0;
    constexpr float kFar = 120.0f;
    struct C { float d2; b3gfx::FrameParams::Night::Area a; };
    std::vector<C> cand;
    const auto consider = [&](const b3gfx::FrameParams::Night::Area& a) {
        const float D[3] = {eye[0] - a.c[0], eye[1] - a.c[1], eye[2] - a.c[2]};
        const float uu = a.u[0] * a.u[0] + a.u[1] * a.u[1] + a.u[2] * a.u[2], vv = a.v[0] * a.v[0] + a.v[1] * a.v[1] + a.v[2] * a.v[2];
        const float s = uu > 1e-8f ? std::clamp((D[0] * a.u[0] + D[1] * a.u[1] + D[2] * a.u[2]) / uu, -1.0f, 1.0f) : 0.0f;
        const float t = vv > 1e-8f ? std::clamp((D[0] * a.v[0] + D[1] * a.v[1] + D[2] * a.v[2]) / vv, -1.0f, 1.0f) : 0.0f;
        float L[3];
        for (int k = 0; k < 3; ++k) L[k] = D[k] - s * a.u[k] - t * a.v[k];
        const float d2 = L[0] * L[0] + L[1] * L[1] + L[2] * L[2];
        if (d2 > kFar * kFar) return;
        const float r = a.range + std::sqrt(uu) + std::sqrt(vv);
        float cl[4];
        for (int k = 0; k < 4; ++k) cl[k] = vp[k] * a.c[0] + vp[4 + k] * a.c[1] + vp[8 + k] * a.c[2] + vp[12 + k];
        if (cl[3] < -r || cl[0] < -cl[3] - r * 2.0f || cl[0] > cl[3] + r * 2.0f || cl[1] < -cl[3] - r * 2.0f || cl[1] > cl[3] + r * 2.0f) return;
        cand.push_back({d2, a});
    };
    for (const NightStrip& t : strips) {
        b3gfx::FrameParams::Night::Area a;
        for (int k = 0; k < 3; ++k) {
            a.c[k] = 0.5f * (t.a[k] + t.b[k]);
            a.u[k] = 0.5f * (t.b[k] - t.a[k]);
            a.v[k] = 0.0f;
            a.face[k] = t.face[k];
            a.colour[k] = t.colour[k];
        }
        a.gain = t.gain;
        a.range = t.range;
        consider(a);
    }
    for (const NightRect& r : rects) {
        b3gfx::FrameParams::Night::Area a;
        std::memcpy(a.c, r.c, sizeof a.c);
        std::memcpy(a.u, r.u, sizeof a.u);
        std::memcpy(a.v, r.v, sizeof a.v);
        std::memcpy(a.face, r.face, sizeof a.face);
        std::memcpy(a.colour, r.colour, sizeof a.colour);
        a.gain = r.gain;
        a.range = r.range;
        consider(a);
    }
    std::sort(cand.begin(), cand.end(), [](const C& x, const C& y) { return x.d2 < y.d2; });
    const int lim = std::min(cap, int(b3gfx::FrameParams::Night::kMaxArea));
    const int k = std::min(lim, int(cand.size()));
    // (nightlights3: faded as the lamps are -- out by the distance of the first one left out, and by rank over the last
    // 4 slots -- so none pops in or out at the cap)
    const float cut = int(cand.size()) > lim ? std::sqrt(cand[std::size_t(lim)].d2) : kFar;
    const int fade = std::min(4, lim / 4);
    for (int i = 0; i < k; ++i) {
        out[i] = cand[std::size_t(i)].a;
        const float d = std::sqrt(cand[std::size_t(i)].d2), u = std::clamp((d - 0.8f * cut) / (0.2f * cut), 0.0f, 1.0f);
        const float rk = fade > 0 ? std::clamp(float(lim - 1 - i) / float(fade), 0.0f, 1.0f) : 1.0f;
        out[i].gain *= (1.0f - u * u * (3.0f - 2.0f * u)) * rk;
    }
    return k;
}

void moon_direction(const float to_sun[3], float out[3]) {
    const float h = std::sqrt(to_sun[0] * to_sun[0] + to_sun[2] * to_sun[2]);
    const float ax = h > 1e-4f ? to_sun[0] / h : 0.0f, az = h > 1e-4f ? to_sun[2] / h : 1.0f;
    const float lo = 10.0f * 3.14159265f / 180.0f, hi = 20.0f * 3.14159265f / 180.0f;
    const float el = std::clamp(std::atan2(to_sun[1], h), lo, hi);
    out[0] = std::cos(el) * ax;
    out[1] = std::sin(el);
    out[2] = std::cos(el) * az;
}

void night_grade(const NightLook& night, b3gfx::FrameParams& fp) {
    b3gfx::FrameParams::Night& n = fp.night;
    n.on = true;
    std::memcpy(n.world, night.world, sizeof n.world);
    n.sat = night.sat;
    n.gamma = night.gamma;
    n.pivot = night.pivot;
    std::memcpy(n.sky, night.sky, sizeof n.sky);
    std::memcpy(n.zenith, night.zenith, sizeof n.zenith);
    std::memcpy(n.horizon, night.horizon, sizeof n.horizon);
    n.stars = night.stars;
    n.cloud = night.cloud;
    n.low_sky[0] = std::clamp(night.low_sky[0], 0.0f, 1.0f);   // nightdist: the low sky (night.frag)
    n.low_sky[1] = std::clamp(night.low_sky[1], 0.0f, 1.0f);
    // the moon at the sun's bearing: every light from the route's sun comes from it (the cars' glint, the track's
    // specular, the relief), so to_sun is the moon's direction from here on
    moon_direction(fp.to_sun, n.moon_dir);
    std::memcpy(fp.to_sun, n.moon_dir, sizeof fp.to_sun);
    std::memcpy(n.car, night.car, sizeof n.car);
    n.flat = std::clamp(night.flat, 0.0f, 0.9f);
    if (night.moon) {
        std::memcpy(n.moon_colour, night.moon_disc, sizeof n.moon_colour);
        n.moon_size = night.moon_size;
        n.halo = night.halo;
        std::memcpy(n.moon_light, night.moonlight, sizeof n.moon_light);
        n.facing = night.facing;
        if (fp.surface.relief <= 0) fp.surface.relief = night.relief;   // the moon lights the track's relief
        if (fp.surface.sheen <= 0) fp.surface.sheen = 0.12f;              // and a glare on the asphalt towards it
    } else {
        n.cloud = 0;
        n.car[2] = 0;
    }
    // the track's full-screen specular (ROAD SHINE): the moon's colour instead of the sun's
    for (int k = 0; k < 3; ++k)
        if (fp.specular[0] > 0 || fp.specular[1] > 0 || fp.specular[2] > 0) fp.specular[k] = night.moon ? 0.3f * night.moonlight[k] : 0.0f;
    // the cars' env map: the moon where the sun's blob was (car.frag's glint follows it); none with the moon off
    for (int k = 0; k < 3; ++k) fp.sun_colour[k] = std::min(1.0f, 0.8f * night.moon_disc[k]);
    fp.sun_colour[3] = night.moon && fp.sun_colour[3] > 0 ? 1.0f : 0.0f;
    // the fog: a colour that the grade turns into the night sky's horizon (distant scenery fades into the sky)
    if (fp.fog_colour[3] > 0)
        for (int k = 0; k < 3; ++k)
            fp.fog_colour[k] = std::pow(night.horizon[k] / night.pivot, 1.0f / std::max(night.gamma, 0.1f)) * night.pivot / std::max(night.world[k], 1e-3f);
    std::memcpy(fp.key_light.dir, n.moon_dir, sizeof fp.key_light.dir);
    std::memcpy(fp.key_light.colour, n.moon_light, sizeof fp.key_light.colour);
    fp.key_light.night = true;
    std::memcpy(n.fixture, night.fixture, sizeof n.fixture);
}

void street_params(const NightLook& night, b3gfx::FrameParams::Night& n) {
    const float d2r = 3.14159265f / 180.0f;
    const float* sh = night.street_shape;
    n.street_shape[0] = std::cos(std::clamp(sh[0], 1.0f, 89.0f) * d2r);
    n.street_shape[1] = std::cos(std::clamp(sh[1], sh[0] + 0.5f, 89.5f) * d2r);
    n.street_shape[2] = std::max(sh[2], 0.5f);
    n.street_shape[3] = std::max(sh[3], 0.0f);
    n.street_range[0] = std::max(sh[4], 1.0f);
    n.street_range[1] = std::max(sh[5], n.street_range[0] + 1.0f);
}

int street_cap(const NightLook& night, bool split) {
    // (round 3e: split screen draws the pass twice, so each view takes half: 16 on HIGH / ULTRA, 4 on MEDIUM)
    const int full_cap = night.street >= 0 ? night.street : (night.lights >= 8 ? 32 : night.lights >= 4 ? 8 : 0);
    return std::min(split && night.street < 0 ? full_cap / 2 : full_cap, int(b3gfx::FrameParams::Night::kMaxStreet));
}

std::uint8_t fixture_tag(b3gfx::DrawItem& it, const b3asset::Texture& tx, const std::string& name, const std::vector<std::string>& list) {
    const std::uint8_t mode = night_fixture_mode(list, name);
    it.night_emissive = mode;
    if (mode == 4 || mode == 5) {   // windows / shop fronts: the texture's mean light and its grid of windows
        const auto g = night_window_grid(tx);
        it.night_mean = g[0];
        it.night_cols = g[1];
        it.night_rows = g[2];
        // (a facade whose texture shows no grid of windows, fewer than 2 x 2, would light whole panels: left dark)
        if (mode == 4 && (g[1] < 2 || g[2] < 2)) it.night_emissive = 0;
    }
    return mode;
}

bool road_board_part(const std::string& part) { return part.rfind("backdrop+28", 0) == 0; }

void road_board_tag(b3gfx::DrawItem& it, bool glow) {
    if (!glow) it.night_emissive = 0;
    else if (it.night_emissive == 6) it.night_emissive = kRoadBoardMode;
}

int road_arrows_env(const char* e, int fallback) {
    if (!e || !*e) return fallback;
    const std::string s = e;
    if (s == "day" || s == "0") return 0;
    if (s == "glow" || s == "1") return 1;
    return fallback;
}

int window_light_env(const char* e, int fallback) {
    if (!e || !*e) return fallback;
    static const char* const kNames[] = {"set", "warm", "neutral", "cool", "mixed"};
    const std::string s = e;
    for (int k = 0; k < 5; ++k)
        if (s == kNames[k] || s == std::to_string(k)) return k;
    return fallback;
}

int window_light_tint(int setting) { return setting == 4 ? 0 : setting >= 1 && setting <= 3 ? setting : -1; }

// ---- nightlights4: windows ------------------------------------------------------------------------------------------

void apply_window_looks(const LightsFile& f, const std::string& version, WindowLooks& looks) {
    for (const LightLine& l : f.lines) {
        if (l.op != LightLine::kTexture || (!l.only.empty() && l.only != version)) continue;
        WindowLook& w = looks[l.texture];
        if (l.has & LightLine::kWinLit) w.lit = l.win_lit;
        if (l.has & LightLine::kWinLevel) w.level = l.win_level;
        if (l.has & LightLine::kWinSeed) w.seed = l.win_seed;
        if (l.has & LightLine::kWinTint) { w.tint = l.win_tint; std::memcpy(w.rgb, l.win_rgb, sizeof w.rgb); }
        if (l.has & LightLine::kWinGrid) { w.grid[0] = l.win_grid[0]; w.grid[1] = l.win_grid[1]; }
        if (l.has & LightLine::kWinRects) { w.rects = l.win_rects; w.rect_shapes = l.win_rect_shapes; }
        if (l.has & LightLine::kWinSigns) { w.signs = l.win_signs; w.sign_shapes = l.win_sign_shapes; }
        if (l.has & LightLine::kNotWindows) w.not_windows = l.not_windows;
        if (l.has & LightLine::kNightAlpha) w.night_alpha = l.night_alpha;
        if (l.has & LightLine::kLampHeads) {
            w.lamp_heads = l.lamp_heads;
            w.lamp_head_shapes = l.lamp_head_shapes;   // (headshape)
            w.lamp_light = l.lamp_light;
            w.lamp_aim = l.lamp_aim;
            w.lamp_painted = l.lamp_painted;   // (painted)
        }
        if (l.has & LightLine::kLampColour) std::memcpy(w.lamp_rgb, l.lamp_colour, sizeof w.lamp_rgb);
        if (l.has & LightLine::kSignLevel) w.sign_level = l.sign_level;
        w.has |= int(l.has & (LightLine::kWinLit | LightLine::kWinLevel | LightLine::kWinSeed | LightLine::kWinTint | LightLine::kWinGrid |
                              LightLine::kWinRects | LightLine::kWinSigns | LightLine::kSignLevel | LightLine::kNotWindows |
                              LightLine::kNightAlpha | LightLine::kLampHeads));
    }
}

std::uint32_t window_key(std::uint32_t win, int bx, int by, int bz, int face, int cx, int cy) {
    // (emissive.frag window_key: the same steps on uints)
    const auto mix = [](std::uint32_t h, std::uint32_t v) { return h ^ (v + 0x9e3779b9u + (h << 6) + (h >> 2)); };
    std::uint32_t h = 0x2545F491u;
    h = mix(h, win);
    h = mix(h, std::uint32_t(bx));
    h = mix(h, std::uint32_t(by));
    h = mix(h, std::uint32_t(bz));
    h = mix(h, std::uint32_t(face));
    h = mix(h, std::uint32_t(cx));
    h = mix(h, std::uint32_t(cy));
    h ^= h >> 16; h *= 0x85ebca6bu; h ^= h >> 13; h *= 0xc2b2ae35u; h ^= h >> 16;
    return h ? h : 1u;
}

// (the keys as an open-addressed table, twice their number in slots, linear probing up to 16 as the shader looks)
// (`cells`: (key, state) pairs in ascending key order, each key once -- a map, or editorlag's sorted vector)
template <class Cells> static void fill_keys(const Cells& cells, WindowTable& out) {
    int slots = 256;
    while (slots < int(cells.size()) * 2 && slots < (1 << 20)) slots *= 2;
    out.slots = slots;
    out.dropped = 0;
    out.keys.assign(std::size_t(slots) * 4, 0);
    out.vals.assign(std::size_t(slots) * 4, 0);
    for (const auto& [key, v] : cells) {
        bool put = false;
        for (int p = 0; p < 16 && !put; ++p) {
            const std::size_t s2 = std::size_t((key + std::uint32_t(p)) & std::uint32_t(slots - 1));
            std::uint8_t* k = &out.keys[s2 * 4];
            if (k[0] | k[1] | k[2] | k[3]) continue;
            for (int b = 0; b < 4; ++b) k[b] = std::uint8_t(key >> (8 * b));
            out.vals[s2 * 4] = v;
            out.vals[s2 * 4 + 3] = 255;
            put = true;
        }
        if (!put) ++out.dropped;
    }
}

void build_window_table(const std::vector<const LightsFile*>& layers, const std::string& version, WindowTable& out) {
    out = WindowTable{};
    // the cells by key, later lines over earlier ones (each cell its own)
    std::map<std::string, int> names;
    for (const LightsFile* f : layers)
        for (const LightLine& l : f->lines)
            if (l.op == LightLine::kCells && (l.only.empty() || l.only == version)) names[l.texture] = 0;
    if (names.empty()) return;
    std::uint16_t id = 0;
    for (auto& [name, v] : names) out.ids[name] = ++id;
    std::map<std::uint32_t, std::uint8_t> cells;
    for (const LightsFile* f : layers)
        for (const LightLine& l : f->lines) {
            if (l.op != LightLine::kCells || (!l.only.empty() && l.only != version)) continue;
            const std::uint16_t w = out.ids[l.texture];
            for (int r = 0; r < l.cell_size[1]; ++r)
                for (int c = 0; c < l.cell_size[0]; ++c) {
                    const std::uint8_t v = l.cells[std::size_t(r) * std::size_t(l.cell_size[0]) + std::size_t(c)];
                    if (!v) continue;
                    cells[window_key(w, l.cell_block[0], l.cell_block[1], l.cell_block[2], l.cell_face, l.cell_at[0] + c, l.cell_at[1] + r)] = v;
                }
        }
    fill_keys(cells, out);
}

void add_head_cells(const std::set<std::array<int, 3>>& cells, WindowTable& out, std::uint8_t state) {
    if (cells.empty()) return;
    // (the table's keys so far, then the heads' over them, in key order: editorlag -- a sorted vector, not a map of every
    //  key, the same pairs in the same order as the map gave, so the same table; a place's ~1.3 million head cells took
    //  a second through the map, at every lights edit and each race's load)
    std::vector<std::pair<std::uint32_t, std::uint8_t>> all;
    all.reserve(std::size_t(out.slots) / 2 + cells.size());
    for (int s2 = 0; s2 < out.slots; ++s2) {
        const std::uint8_t* k = &out.keys[std::size_t(s2) * 4];
        const std::uint32_t key = std::uint32_t(k[0]) | std::uint32_t(k[1]) << 8 | std::uint32_t(k[2]) << 16 | std::uint32_t(k[3]) << 24;
        if (key) all.emplace_back(key, out.vals[std::size_t(s2) * 4]);
    }
    const int face = state == kHeadPaintedState ? 1 : 0;   // (painttube: the painted cells, kPaintCell apart, keyed apart)
    for (const auto& c : cells) all.emplace_back(window_key(kHeadWin, c[0], c[1], c[2], face, 0, 0), state);
    std::stable_sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::size_t n = 0;   // each key once, the last given (a head over the table's, as the map's assignment)
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (n > 0 && all[n - 1].first == all[i].first) all[n - 1] = all[i];
        else all[n++] = all[i];
    }
    all.resize(n);
    const int dropped = out.dropped;
    fill_keys(all, out);
    out.dropped += dropped;
}

void add_window_rects(const WindowLooks& looks, WindowTable& out) {
    out.rects.clear();
    out.rect_at.clear();
    out.sign_count.clear();
    out.rect_count = 0;
    out.rect_dropped = 0;
    out.crowded_cells = 0;
    std::string crowded;   // (the first texture with a cell of more than two panes: the log line)
    std::vector<std::uint8_t>& t = out.rects;
    const auto put16 = [&](std::size_t at, std::uint32_t v) {
        t[at] = std::uint8_t(v >> 8);
        t[at + 1] = std::uint8_t(v & 0xFF);
    };
    for (const auto& [name, l] : looks) {
        // nightwin2 (the owner's ask): a lamp head's rect (heads=) glows as a lit lamp: a sign flagged a lamp (its glow
        // the lamp's colour over the texture's detail), not a ball
        const bool heads = (l.has & LightLine::kLampHeads) && !l.lamp_heads.empty();
        const bool wins = (l.has & LightLine::kWinRects) && !l.rects.empty();
        const bool signs = ((l.has & LightLine::kWinSigns) && !l.signs.empty()) || heads;
        if (!wins && !signs) continue;
        std::vector<std::array<float, 4>> all = wins ? l.rects : std::vector<std::array<float, 4>>{};
        std::vector<std::uint8_t> flags;   // (shape | sign << 2 | lamp << 3)
        for (std::size_t k = 0; k < all.size(); ++k) flags.push_back(k < l.rect_shapes.size() ? l.rect_shapes[k] : 0);
        if (l.has & LightLine::kWinSigns)
            for (std::size_t k = 0; k < l.signs.size(); ++k) {
                all.push_back(l.signs[k]);
                flags.push_back(std::uint8_t((k < l.sign_shapes.size() ? l.sign_shapes[k] : 0) | 4));
            }
        // beamface (the owner's AS floodlight hoods, shining up at the signs: the lens on top and the housing's underside
        // share the texels and both glowed): a beam head (light=beam) aimed up or down glows only on the faces turned that
        // way -- bits 4-5: 1 up, 2 down (aim=manual, a globe: every face)
        const std::uint8_t face = (l.lamp_light == 1 && l.lamp_aim != 2) ? std::uint8_t(l.lamp_aim == 1 ? 1 : 2) : std::uint8_t(0);
        if (heads)   // (headshape: in its shape, as a window's)
            for (std::size_t k = 0; k < l.lamp_heads.size(); ++k) {
                all.push_back(l.lamp_heads[k]);
                flags.push_back(std::uint8_t((k < l.lamp_head_shapes.size() ? l.lamp_head_shapes[k] : 0) | 4 | 8 | face << 4));
            }
        const int n = int(all.size()), nwin = wins ? int(l.rects.size()) : 0;
        // the rectangles as the shader reads them (16-bit, the flags in the low bits)
        std::vector<std::array<std::uint32_t, 4>> q(static_cast<std::size_t>(n));
        std::vector<std::array<float, 4>> qf(static_cast<std::size_t>(n));
        for (int k = 0; k < n; ++k) {
            auto& v = q[std::size_t(k)];
            for (int j2 = 0; j2 < 4; ++j2) v[std::size_t(j2)] = std::uint32_t(std::clamp(std::lround(all[std::size_t(k)][std::size_t(j2)] * 65535.0f), 0L, 65535L));
            v[0] = (v[0] & ~3u) | (flags[std::size_t(k)] & 3u);
            v[2] = (v[2] & ~1u) | ((flags[std::size_t(k)] >> 2) & 1u);
            v[3] = (v[3] & ~1u) | ((flags[std::size_t(k)] >> 3) & 1u);   // (nightwin2: a lamp head)
            v[1] = (v[1] & ~3u) | ((flags[std::size_t(k)] >> 4) & 3u);   // (beamface: the faces it glows on)
            qf[std::size_t(k)] = {float(v[0] & ~3u) / 65535.0f, float(v[1] & ~3u) / 65535.0f, float(v[2] & ~1u) / 65535.0f, float(v[3] & ~1u) / 65535.0f};
        }
        // the pane grid (the mask, nightlights6 + the owner's pick): per cell of a G x G grid over the texture's square
        // the windows that reach into it, and the signs, at most kGridPanes each -- the shader fetches its cell and
        // tests those alone (the same shapes, edges and nearest-centre rule as a search of every rectangle). G the
        // smallest of 32 .. kMaxGrid with no cell over kGridPanes (else the largest: those cells keep their first two)
        int g = 32, over = 0;
        std::vector<std::array<std::uint16_t, 2 * kGridPanes>> cells;
        for (;; g *= 2) {
            cells.assign(std::size_t(g) * std::size_t(g), {});
            std::vector<std::uint8_t> cnt(cells.size() * 2, 0);
            over = 0;
            const float eps = 1e-5f;   // (a cell's edge: both sides, so a pixel's float rounding finds its pane either way)
            for (int k = 0; k < n; ++k) {
                const auto& r = qf[std::size_t(k)];
                if (!(r[2] > r[0] && r[3] > r[1])) continue;
                const int x0 = std::clamp(int(std::floor((r[0] - eps) * float(g))), 0, g - 1), x1 = std::clamp(int(std::floor((r[2] + eps) * float(g))), 0, g - 1);
                const int y0 = std::clamp(int(std::floor((r[1] - eps) * float(g))), 0, g - 1), y1 = std::clamp(int(std::floor((r[3] + eps) * float(g))), 0, g - 1);
                const int side = k < nwin ? 0 : 1;
                for (int y = y0; y <= y1; ++y)
                    for (int x = x0; x <= x1; ++x) {
                        const std::size_t c = std::size_t(y) * std::size_t(g) + std::size_t(x);
                        std::uint8_t& m = cnt[c * 2 + std::size_t(side)];
                        if (m < kGridPanes) cells[c][std::size_t(side * kGridPanes + m)] = std::uint16_t(k + 1);
                        else if (m == kGridPanes) ++over;
                        if (m < 255) ++m;
                    }
            }
            if (over == 0 || g >= kMaxGrid) break;
        }
        const std::size_t need = 1 + 4 * std::size_t(g) * std::size_t(g) + 2 * std::size_t(n);
        if (std::size_t(out.rect_count) + need > std::size_t(kMaxWinTableTexels)) {   // (the table full: this one on the grid)
            if (out.rect_dropped++ == 0)
                std::fprintf(stderr, "[b3night] window rectangles: the table is full (%d texels): %s and any later ones lit as the grid\n",
                             kMaxWinTableTexels, name.c_str());
            continue;
        }
        if (over && out.crowded_cells == 0) crowded = name;
        out.crowded_cells += over;
        const int first = out.rect_count;
        out.rect_count += int(need);
        t.resize(std::size_t(out.rect_count) * 4, 0);
        std::size_t at = std::size_t(first) * 4;
        put16(at, std::uint32_t(g));   // (the header: the grid's size)
        at += 4;
        for (int side = 0; side < 2; ++side)   // (the windows' grid, then the signs': two texels a cell)
            for (const auto& c : cells)
                for (int j2 = 0; j2 < kGridPanes; ++j2) {
                    put16(at + 2 * std::size_t(j2 & 1), c[std::size_t(side * kGridPanes + j2)]);
                    if (j2 & 1) at += 4;
                }
        for (int k = 0; k < n; ++k) {   // the rectangles
            for (int j2 = 0; j2 < 4; ++j2) put16(at + 2 * std::size_t(j2), q[std::size_t(k)][std::size_t(j2)]);
            at += 8;
        }
        out.rect_at[name] = {first, nwin};
        if (signs) out.sign_count[name] = n - nwin;
    }
    if (out.crowded_cells)
        std::fprintf(stderr, "[b3night] window rectangles: %d grid cells reach more than %d panes (first: %s): there the first ones\n",
                     out.crowded_cells, kGridPanes, crowded.c_str());
    // whole rows of rect_width texels
    const std::size_t row = std::size_t(out.rect_width) * 4;
    if (!t.empty()) t.resize((t.size() + row - 1) / row * row, 0);
}

void window_tag(b3gfx::DrawItem& it, std::uint8_t mode, const std::string& name, const WindowLooks& looks, const WindowTable& table) {
    // nightlights6: the texture's opacity at night (the owner's override: 255 opaque, else its alpha x n / 32; 0 as by day)
    it.night_alpha = 0;
    if (const auto w = looks.find(name); w != looks.end() && (w->second.has & LightLine::kNightAlpha))
        it.night_alpha = w->second.night_alpha <= 0.0f ? std::uint8_t(255) : std::uint8_t(std::clamp(std::lround(w->second.night_alpha * 32.0f), 1L, 254L));
    // nightlights6: a texture with windows drawn by hand is a windows texture, whatever it was taken for
    if (const auto r = table.rect_at.find(name); r != table.rect_at.end()) {
        it.night_rect_first = std::uint32_t(r->second.first);
        it.night_rect_count = std::uint16_t(r->second.second);
        const auto sc = table.sign_count.find(name);
        it.night_sign_count = sc != table.sign_count.end() ? std::uint16_t(sc->second) : 0;
        if (it.night_rect_count > 0) { it.night_emissive = 4; mode = 4; }
        else if (mode == 0) it.night_emissive = mode = 9;   // (signs only, an unlit texture: the draw lights them, nothing else;
                                                            //  a windows kind keeps its grid, the signs on it)
    }
    if (const auto w = looks.find(name); w != looks.end() && (w->second.has & LightLine::kSignLevel))
        it.night_sign_level = std::uint8_t(std::clamp(std::lround(w->second.sign_level * 32.0f), 1L, 255L));
    if (mode != 4) {   // (nightwin2: a lamp head's glow colour in the windows' tint, unused by a draw without windows)
        if (const auto w = looks.find(name); w != looks.end() && (w->second.has & LightLine::kLampHeads))
            for (int k = 0; k < 3; ++k) it.night_tint_rgb[k] = std::uint8_t(std::clamp(std::lround(w->second.lamp_rgb[k] * 64.0f), 0L, 255L));
        return;
    }
    if (const auto w = looks.find(name); w != looks.end()) {
        const WindowLook& l = w->second;
        if (l.has & LightLine::kWinLit) it.night_lit = std::uint8_t(std::clamp(std::lround(l.lit * 255.0f), 1L, 255L));
        if (l.has & LightLine::kWinLevel) it.night_level = std::uint8_t(std::clamp(std::lround(l.level * 64.0f), 1L, 255L));
        if (l.has & LightLine::kWinSeed) it.night_seed = std::uint16_t(l.seed);
        if (l.has & LightLine::kWinTint) {
            it.night_tint = std::uint8_t(l.tint);
            for (int k = 0; k < 3; ++k) it.night_tint_rgb[k] = std::uint8_t(std::clamp(std::lround(l.rgb[k] * 64.0f), 0L, 255L));
        }
        if (l.has & LightLine::kWinGrid) {   // (a grid given: lit even where the texture's own grid was too small to find)
            it.night_cols = std::uint8_t(l.grid[0]);
            it.night_rows = std::uint8_t(l.grid[1]);
            it.night_emissive = 4;
        }
    }
    if (const auto t = table.ids.find(name); t != table.ids.end()) it.night_win = t->second;
}

int draw_unit(const b3asset::DrawRange& d) {
    int u = -1;
    return std::sscanf(d.part.c_str(), "unit %d", &u) == 1 ? u : -1;
}

void assign_units(const std::vector<std::array<float, 3>>& centres, NightLightSet& s) {
    if (centres.empty()) return;
    const auto nearest = [&](const float* p) {
        int best = -1;
        float bd = 1e30f;
        for (std::size_t i = 0; i < centres.size(); ++i) {
            const float dx = centres[i][0] - p[0], dz = centres[i][2] - p[2], d = dx * dx + dz * dz;
            if (d < bd) { bd = d; best = int(i); }
        }
        return best;
    };
    for (NightStreet& l : s.lamps) if (l.unit < 0 && l.manual) l.unit = nearest(l.pos);
    for (NightBoard& b : s.boards) if (b.unit < 0 && b.manual) b.unit = nearest(b.pos);
    for (NightGlow& g : s.glows) if (g.unit < 0 && g.manual) g.unit = nearest(g.pos);
    for (NightStrip& t : s.strips) if (t.unit < 0) { const float c[3] = {0.5f * (t.a[0] + t.b[0]), 0.5f * (t.a[1] + t.b[1]), 0.5f * (t.a[2] + t.b[2])}; t.unit = nearest(c); }
    for (NightRect& r : s.rects) if (r.unit < 0) r.unit = nearest(r.c);
}

void apply_far_glow(const LightsFile& f, const std::string& version, FarGlow& out) {
    for (const LightLine& l : f.lines) {
        if (l.op != LightLine::kFarGlow || (!l.only.empty() && l.only != version)) continue;
        if (l.far_near >= 0) {   // (as a drop: the default's 0.65 stays exactly 0.65)
            out.drop = 1.0f - l.far_near;
            out.level = l.far_near;
        }
        if (l.far_far >= 0) out.drop_far = std::max(out.level - l.far_far, 0.0f);
        if (l.far_pools >= 0) out.pools = l.far_pools;
    }
}

FarReach far_reach_env() {
    FarReach r;
    if (const char* e = std::getenv("B3_NIGHT_FAR"); e && *e) {
        float v[3] = {r.reach, r.fade, r.budget};
        for (int k = 0; k < 3 && e && *e; ++k) {
            char* end = nullptr;
            const float x = std::strtof(e, &end);
            if (end == e) break;
            v[k] = x;
            e = *end == ',' ? end + 1 : end;
        }
        r.reach = std::clamp(v[0], 50.0f, 3000.0f);
        r.fade = std::clamp(v[1], 0.0f, r.reach - 1.0f);
        r.budget = std::clamp(v[2], 0.0f, 64.0f);
    }
    return r;
}

int select_far_lamps(const std::vector<NightStreet>& lamps, const float eye[3], const float vp[16], float range, float ref_height, float cut,
                     float strength, int cap, b3gfx::FrameParams::Night::FarStreet* out, float* from, const FarReach& reach,
                     const std::vector<float>* unit_alpha) {
    if (from) *from = 1e9f;
    if (cap <= 0 || !(strength > 0.0f)) return 0;
    const float far = std::max(reach.reach, cut + 1.0f), fade_from = std::clamp(reach.fade, cut, far - 1.0f);
    const float start = 0.8f * cut;
    const auto ua = [&](int unit) {
        if (!unit_alpha || unit < 0) return 1.0f;
        return std::size_t(unit) < unit_alpha->size() ? (*unit_alpha)[std::size_t(unit)] : 0.0f;
    };
    std::vector<std::pair<float, int>> cand;
    for (std::size_t i = 0; i < lamps.size(); ++i) {
        const float* p = lamps[i].pos;
        const float d2 = (p[0] - eye[0]) * (p[0] - eye[0]) + (p[1] - eye[1]) * (p[1] - eye[1]) + (p[2] - eye[2]) * (p[2] - eye[2]);
        if (d2 < start * start || d2 > far * far) continue;
        if (!(ua(lamps[i].unit) > 0.0f)) continue;
        const float r = range * street_scale(lamps[i].height, ref_height) * lamps[i].scale;
        const float c[3] = {p[0], p[1] - 0.5f * r, p[2]};
        float cl[4];
        for (int k = 0; k < 4; ++k) cl[k] = vp[k] * c[0] + vp[4 + k] * c[1] + vp[8 + k] * c[2] + vp[12 + k];
        const float rr = r * 1.2f;
        if (cl[3] < -rr || cl[0] < -cl[3] - rr * 2.0f || cl[0] > cl[3] + rr * 2.0f || cl[1] < -cl[3] - rr * 2.0f || cl[1] > cl[3] + rr * 2.0f) continue;
        cand.emplace_back(d2, int(i));
    }
    std::sort(cand.begin(), cand.end());
    const int k = std::min(cap, int(cand.size()));
    // at the cap: faded out by the first left out's distance (continuous as the camera moves) and by rank over the last
    // eighth of the slots (a lamp turning into the view nearer than the rest: the one pushed out was already at 0)
    const float cap_cut = int(cand.size()) > cap ? std::sqrt(cand[std::size_t(cap)].first) : 1e9f;
    const int rank_fade = std::max(cap / 8, 1);
    float nearest_reach = 1e9f;
    for (int i = 0; i < k; ++i) {
        const NightStreet& l = lamps[std::size_t(cand[std::size_t(i)].second)];
        b3gfx::FrameParams::Night::FarStreet& s = out[i];
        std::memcpy(s.pos, l.pos, sizeof l.pos);
        std::memcpy(s.colour, l.colour, sizeof l.colour);
        const float d = std::sqrt(cand[std::size_t(i)].first);
        const float in = std::clamp((d - start) / std::max(cut - start, 1.0f), 0.0f, 1.0f);
        const float o = std::clamp((d - fade_from) / std::max(far - fade_from, 1.0f), 0.0f, 1.0f);
        const float c = cap_cut < 1e8f ? std::clamp((d - 0.85f * cap_cut) / (0.15f * cap_cut), 0.0f, 1.0f) : 0.0f;
        const float rk = std::clamp(float(cap - 1 - i) / float(rank_fade), 0.0f, 1.0f);
        s.gain = (in * in * (3.0f - 2.0f * in)) * (1.0f - o * o * (3.0f - 2.0f * o)) * (1.0f - c * c * (3.0f - 2.0f * c)) * rk * strength *
                 ua(l.unit) * std::clamp(0.35f + l.height / 20.0f, 0.6f, 1.0f) * l.gain;
        s.scale = street_scale(l.height, ref_height) * l.scale;
        nearest_reach = std::min(nearest_reach, d - range * s.scale);
    }
    if (from && k > 0) *from = std::max(nearest_reach, 0.0f);
    return k;
}

// nightlights6: the region rule (night_lights.h)
LampHeads lamp_heads(const std::vector<const LightsFile*>& layers, const std::string& version) {
    LampHeads h;
    for (const LightsFile* f : layers)
        for (const LightLine& l : f->lines)
            if (l.op == LightLine::kTexture && (l.has & LightLine::kLampHeads) && for_version(l, version)) {
                if (l.lamp_heads.empty()) h.lines.erase(l.texture);   // (heads=none: back to the port's own)
                else h.lines[l.texture] = &l;
            }
    return h;
}

std::vector<NightLampName> names_without_heads(const std::string& region, const LampHeads& heads) {
    std::vector<NightLampName> v = night_lamp_names(region);
    v.erase(std::remove_if(v.begin(), v.end(), [&](const NightLampName& n) { return heads.lines.count(n.name) > 0; }), v.end());
    return v;
}

// beamaim: the track's large faces (BoardFaces) by kBoardCell columns, world space (instances through their placement)
void board_faces(const b3asset::Model& m, BoardFaces& out) {
    out = BoardFaces{};
    for (const b3asset::DrawRange& d : m.draws) {
        const float* T = d.transform >= 0 && std::size_t(d.transform) < m.transforms.size() ? m.transforms[std::size_t(d.transform)].data() : nullptr;
        for (std::uint32_t i = d.first_index; i + 2 < d.first_index + d.index_count && i + 2 < m.indices.size(); i += 3) {
            std::array<float, 9> t{};
            for (int c = 0; c < 3; ++c) {
                const float* p = m.vertices[m.indices[i + std::uint32_t(c)]].pos;
                for (int k = 0; k < 3; ++k) t[std::size_t(3 * c + k)] = T ? T[k] * p[0] + T[4 + k] * p[1] + T[8 + k] * p[2] + T[12 + k] : p[k];
            }
            const float a[3] = {t[3] - t[0], t[4] - t[1], t[5] - t[2]}, b[3] = {t[6] - t[0], t[7] - t[1], t[8] - t[2]};
            const float n[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
            if (0.5f * std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) < kBoardArea) continue;
            const std::uint32_t id = std::uint32_t(out.tri.size());
            out.tri.push_back(t);
            const float lo[2] = {std::min({t[0], t[3], t[6]}), std::min({t[2], t[5], t[8]})}, hi[2] = {std::max({t[0], t[3], t[6]}), std::max({t[2], t[5], t[8]})};
            for (int x = int(std::floor(lo[0] / kBoardCell)); x <= int(std::floor(hi[0] / kBoardCell)); ++x)
                for (int z = int(std::floor(lo[1] / kBoardCell)); z <= int(std::floor(hi[1] / kBoardCell)); ++z) out.cells[{x, z}].push_back(id);
        }
    }
}

namespace {
// the point of triangle t (9 floats) nearest p (Ericson, Real-Time Collision Detection 5.1.5)
void closest_on_triangle(const std::array<float, 9>& t, const float p[3], float out[3]) {
    const float* a = &t[0];
    const float* b = &t[3];
    const float* c = &t[6];
    float ab[3], ac[3], ap[3];
    for (int k = 0; k < 3; ++k) { ab[k] = b[k] - a[k]; ac[k] = c[k] - a[k]; ap[k] = p[k] - a[k]; }
    const auto dot = [](const float* x, const float* y) { return x[0] * y[0] + x[1] * y[1] + x[2] * y[2]; };
    const float d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) { std::memcpy(out, a, 3 * sizeof(float)); return; }
    float bp[3];
    for (int k = 0; k < 3; ++k) bp[k] = p[k] - b[k];
    const float d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) { std::memcpy(out, b, 3 * sizeof(float)); return; }
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) { const float v = d1 / (d1 - d3); for (int k = 0; k < 3; ++k) out[k] = a[k] + v * ab[k]; return; }
    float cp[3];
    for (int k = 0; k < 3; ++k) cp[k] = p[k] - c[k];
    const float d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) { std::memcpy(out, c, 3 * sizeof(float)); return; }
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) { const float w = d2 / (d2 - d6); for (int k = 0; k < 3; ++k) out[k] = a[k] + w * ac[k]; return; }
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) {
        const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        for (int k = 0; k < 3; ++k) out[k] = b[k] + w * (c[k] - b[k]);
        return;
    }
    const float den = 1.0f / (va + vb + vc), v = vb * den, w = vc * den;
    for (int k = 0; k < 3; ++k) out[k] = a[k] + ab[k] * v + ac[k] * w;
}
}  // namespace

bool board_above(const BoardFaces& f, const float p[3], float out[3]) {
    float best = kBoardReach * kBoardReach;
    bool found = false;
    std::set<std::uint32_t> seen;
    const int cx = int(std::floor(p[0] / kBoardCell)), cz = int(std::floor(p[2] / kBoardCell));
    const int r = int(std::ceil(kBoardReach / kBoardCell));
    for (int x = cx - r; x <= cx + r; ++x)
        for (int z = cz - r; z <= cz + r; ++z) {
            const auto it = f.cells.find({x, z});
            if (it == f.cells.end()) continue;
            for (const std::uint32_t id : it->second) {
                if (!seen.insert(id).second) continue;
                const std::array<float, 9>& t = f.tri[id];
                float q[3];
                // (the board's point nearest a point kBoardLift above the lamp: a lamp level with a board's foot, in front
                //  of it, aims up its face, not along its edge)
                const float pl[3] = {p[0], p[1] + kBoardLift, p[2]};
                closest_on_triangle(t, pl, q);
                const float d[3] = {q[0] - p[0], q[1] - p[1], q[2] - p[2]};
                const float d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
                if (!(d2 < best) || d2 < 1e-4f) continue;
                const float dl = std::sqrt(d2);
                if (d[1] < kBoardRise * dl) continue;   // (above: at least ~17 degrees up)
                // (its face turned to the lamp: the plane's normal, the lamp's side, against the way back to the lamp)
                const float a[3] = {t[3] - t[0], t[4] - t[1], t[5] - t[2]}, b[3] = {t[6] - t[0], t[7] - t[1], t[8] - t[2]};
                float n[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
                const float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                if (!(nl > 0)) continue;
                float side = (n[0] * -d[0] + n[1] * -d[1] + n[2] * -d[2]) / (nl * dl);
                if (side < 0) side = -side;   // (either side of the plane: the one the lamp is on)
                if (side < kBoardFacing) continue;
                best = d2;
                std::memcpy(out, q, sizeof(float) * 3);
                found = true;
            }
        }
    return found;
}

void build_head_lamps(const b3asset::Model& m, const std::string& region, const std::string& route, const LampHeads& heads,
                      std::vector<NightStreet>& out, std::map<std::string, int>* per_texture, std::set<std::array<int, 3>>* head_cells,
                      std::set<std::array<int, 3>>* painted_cells) {
    out.clear();
    if (per_texture) per_texture->clear();
    BoardFaces boards;   // (beamaim: built when a beam is aimed up)
    bool boards_built = false;
    for (const auto& [tex, line] : heads.lines) {
        // (one texture at a time: its lamps take its line's colour and glow; tint 1, the warm white, unless lampcolour=)
        std::vector<NightLampName> names;
        for (const auto& r : line->lamp_heads) {
            NightLampName n{tex.c_str(), 1, NightLampName::kHead};
            std::memcpy(n.uv, r.data(), sizeof n.uv);
            n.painted = line->lamp_painted;   // (painted)
            names.push_back(n);
        }
        std::vector<NightStreet> got;
        build_lamps(m, region, route, false, got, &names, head_cells, true, painted_cells);   // (flathead: painted squares too)
        for (NightStreet& s : got) {
            s.manual = true;   // (the file's own: `generated off` keeps them)
            // nightwin2 (the owner's ask): no glowing ball -- the part of the texture marked glows (its signs= rect) -- and
            // the light falls straight from the head in its own shape: a square pool turned and sized as the head (seen
            // from above), widening with the drop
            s.glow = false;
            s.square = line->lamp_light == 1 ? 2 : 1;
            std::memcpy(s.lens, s.head_lens, sizeof s.lens);
            std::memcpy(s.along, s.head_along, sizeof s.along);
            if (line->lamp_aim == 1) {   // (aim=up: on top of the piece, lighting upwards)
                s.pos[1] += 0.2f + s.extent;
                s.dir[0] = 0.0f; s.dir[1] = 1.0f; s.dir[2] = 0.0f;
                if (line->lamp_light == 1) {   // beamaim (night_lights.h): a beam aimed up lights the board above it
                    if (!boards_built) { board_faces(m, boards); boards_built = true; }
                    float q[3];
                    if (board_above(boards, s.pos, q)) {
                        const float d[3] = {q[0] - s.pos[0], q[1] - s.pos[1], q[2] - s.pos[2]};
                        const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                        for (int k = 0; k < 3; ++k) s.dir[k] = d[k] / dl;
                    }
                }
            }
            if (line->has & LightLine::kLampColour) std::memcpy(s.colour, line->lamp_colour, sizeof s.colour);
            out.push_back(s);
        }
        if (per_texture) (*per_texture)[tex] = int(got.size());
    }
}

}  // namespace b3night
