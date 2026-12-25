// main.cpp -- Burnout 3 RTX setup: the window (setup.h does the work). One page: the disc image, the folder, what to
// download, one button that installs and later plays.
//   burnout3-rtx                                     the window
//   burnout3-rtx --install --disc F --folder D [--list L] [--no-rooms] [--no-cars]    no window (tests, scripts)
//   burnout3-rtx --clicks "x,y x,y .." --shot out.bmp   the real window, clicked at these places of the page, then drawn into a file (tests)
//   burnout3-rtx --picture out.bmp [--state start|busy|ready|error]                   draws the page into a file (tests)
#include "setup.h"

#include "b3launcher/draw.h"
#include "b3launcher/font.h"
#include "b3launcher/spawn.h"
#include "b3port/fileio.h"

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <thread>

#ifndef B3SETUP_LIST
#define B3SETUP_LIST "https://github.com/Kim2091/burnout3-rtx/releases/latest/download/files.txt"
#endif

// the typeface (Kanit, SIL Open Font License, font/OFL.txt), so that the page looks the same on every system
#define EMBED(name, file) \
    __asm__(".section .rodata,\"a\"\n.balign 16\n.globl " #name "\n" #name ":\n.incbin \"" file "\"\n.globl " #name "_end\n" #name "_end:\n.byte 0\n.text\n"); \
    extern "C" const unsigned char name[], name##_end[];
#ifdef _WIN32
#undef EMBED
#define EMBED(name, file) \
    __asm__(".section .rdata,\"dr\"\n.balign 16\n.globl " #name "\n" #name ":\n.incbin \"" file "\"\n.globl " #name "_end\n" #name "_end:\n.byte 0\n.text\n"); \
    extern "C" const unsigned char name[], name##_end[];
#endif
EMBED(b3setup_font_regular, "src/b3setup/font/Kanit-Regular.ttf")
EMBED(b3setup_font_bold, "src/b3setup/font/Kanit-Bold.ttf")
// before and after beside the two options (tools/setup_pictures.py)
EMBED(b3setup_cars_original, "src/b3setup/pictures/cars-original.png")
EMBED(b3setup_cars_new, "src/b3setup/pictures/cars-new.png")
EMBED(b3setup_rooms_original, "src/b3setup/pictures/rooms-original.png")
EMBED(b3setup_rooms_new, "src/b3setup/pictures/rooms-new.png")

namespace {
namespace fs = std::filesystem;
namespace dr = b3launcher::draw;
using namespace b3setup;

constexpr float W = 960, H = 700, M = 48;
constexpr unsigned kInk = 0xF4F1EC, kDim = 0xA9A6A0, kBack = 0x14161A, kCard = 0x1F2329, kLine = 0x343A43, kHot = 0xFF7A1A, kHotLight = 0xFF9A4A, kGood = 0x6FCF7C, kBad = 0xFF7468;

struct App {
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    std::unique_ptr<b3launcher::Text> text;
    SDL_Texture* pics[4] = {};                    // cars original, cars new, rooms original, rooms new
    float scale = 1;
    std::string list = B3SETUP_LIST;
    fs::path disc, folder;
    std::string disc_error, note, system_error;
    bool rooms = true, cars = true, ready = false, fullscreen = true;
    int size = 0;                                 // kSizes
    std::unique_ptr<Progress> job;
    std::thread worker;
    float mx = -1, my = -1;
    float cx = -1, cy = -1;                       // where the click was: the mouse may have moved on in the same frame
    bool down = false, click = false;             // the left button
    int focus = -1, items = 0;                    // the keyboard's place
    bool enter = false, quit = false;
    std::mutex dialog;                            // the file dialogs answer on their own thread
    std::string picked_disc, picked_folder;
    std::intptr_t game = 0;
};
struct Size { const char* name; int w, h; };
constexpr Size kSizes[] = {{"Same as the screen", 0, 0}, {"1920 x 1080", 1920, 1080}, {"2560 x 1440", 2560, 1440}, {"3440 x 1440", 3440, 1440}, {"3840 x 2160", 3840, 2160}};

fs::path settings_file() {
    static fs::path p;
    if (p.empty())
        if (const auto t = b3io::getenv("B3SETUP_SETTINGS")) p = b3io::u8path(*t) / "settings.txt";   // tests: another folder for them
        else if (char* s = SDL_GetPrefPath("", "burnout3-rtx")) { p = b3io::u8path(s) / "settings.txt"; SDL_free(s); }
    return p;
}
void load_text(App& a) {   // font.cpp reads its faces from files: ours are put beside the settings
    const auto put_file = [](const char* n, const unsigned char* b, const unsigned char* e) {
        const fs::path p = settings_file().parent_path() / n;
        std::error_code ec;
        if (fs::file_size(p, ec) != std::uintmax_t(e - b) || ec) b3io::replace_file(p, std::string_view(reinterpret_cast<const char*>(b), std::size_t(e - b)));
        return b3io::u8string(p);
    };
    if (!settings_file().empty()) {
        b3io::setenv("B3LAUNCHER_FONT", put_file("Kanit-Regular.ttf", b3setup_font_regular, b3setup_font_regular_end));
        b3io::setenv("B3LAUNCHER_FONT_BOLD", put_file("Kanit-Bold.ttf", b3setup_font_bold, b3setup_font_bold_end));
    }
    a.text = std::make_unique<b3launcher::Text>(a.ren);
    a.text->load();
}
void save(const App& a) {
    const std::string s = "disc\t" + b3io::u8string(a.disc) + "\nfolder\t" + b3io::u8string(a.folder) + "\nrooms\t" + (a.rooms ? "1" : "0") + "\ncars\t" + (a.cars ? "1" : "0") +
                          "\nfullscreen\t" + (a.fullscreen ? "1" : "0") + "\nsize\t" + std::to_string(a.size) + "\n";
    if (!settings_file().empty()) b3io::replace_file(settings_file(), s);
}
void load(App& a) {
    if (std::FILE* f = settings_file().empty() ? nullptr : b3io::fopen(settings_file(), "rb")) {
        char l[4096];
        while (std::fgets(l, sizeof l, f)) {
            std::string s(l);
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
            const std::size_t t = s.find('\t');
            if (t == std::string::npos) continue;
            const std::string k = s.substr(0, t), v = s.substr(t + 1);
            if (k == "disc") a.disc = b3io::u8path(v);
            else if (k == "folder") a.folder = b3io::u8path(v);
            else if (k == "rooms") a.rooms = v == "1";
            else if (k == "cars") a.cars = v == "1";
            else if (k == "fullscreen") a.fullscreen = v == "1";
            else if (k == "size") a.size = std::clamp(std::atoi(v.c_str()), 0, int(std::size(kSizes)) - 1);
        }
        std::fclose(f);
    }
    if (a.folder.empty()) {
#ifdef _WIN32
        // beside the program's drive, not in the user's documents (many of those are synced to the cloud: 30 GB)
        a.folder = b3io::u8path("C:\\Games\\Burnout 3 RTX");
#else
        if (const char* h = SDL_GetUserFolder(SDL_FOLDER_HOME)) a.folder = b3io::u8path(h) / "Games" / "burnout3-rtx";
#endif
    }
}

// ---- the page's pieces ----

bool hot(App& a, const SDL_FRect& r) { return a.mx >= r.x && a.mx < r.x + r.w && a.my >= r.y && a.my < r.y + r.h; }
void put(App& a, std::string_view s, float x, float y, float size, unsigned c, bool bold = false) { a.text->draw(s, x, y, size, dr::rgba(c), bold); }

// one thing that can be clicked or chosen with Tab and Enter
bool press(App& a, const SDL_FRect& r, bool enabled, bool& focused) {
    if (!enabled) { focused = false; return false; }
    focused = a.focus == a.items++;
    if (focused) dr::round_rect_outline({r.x - 4, r.y - 4, r.w + 8, r.h + 8}, 12, 2, dr::rgba(kInk, .85f));
    return (a.click && a.cx >= r.x && a.cx < r.x + r.w && a.cy >= r.y && a.cy < r.y + r.h) || (focused && a.enter);
}
bool button(App& a, const SDL_FRect& r, std::string_view s, bool main, bool enabled = true) {
    bool f;
    const bool hit = press(a, r, enabled, f), over = enabled && hot(a, r);
    const SDL_FColor c = !enabled ? dr::rgba(kLine) : main ? dr::rgba(over ? kHotLight : kHot) : dr::rgba(over ? 0x444C58 : kLine);
    dr::round_rect(r, 9, c);
    const float size = main ? 22.f : 16.f, w = a.text->width(s, size, main);
    put(a, s, r.x + (r.w - w) / 2, r.y + (r.h - a.text->line_height(size)) / 2, size, !enabled ? kDim : main ? kBack : kInk, main);
    return hit;
}
void tick(App& a, float x, float y, std::string_view s, std::string_view more, bool& on, bool enabled) {
    const SDL_FRect box{x, y, 22, 22}, all{x, y, 34 + a.text->width(s, 17), 22};
    bool f;
    if (press(a, all, enabled, f)) { on = !on; save(a); }
    dr::round_rect(box, 5, dr::rgba(on ? kHot : kLine, enabled ? 1.f : .5f));
    if (on) dr::check(x + 11, y + 11, 13, 2.5f, dr::rgba(kBack));
    put(a, s, x + 34, y - 1, 17, enabled ? kInk : kDim);
    put(a, more, x + 34, y + 21, 14, kDim);
}
void load_pictures(App& a) {
    const std::pair<const unsigned char*, const unsigned char*> l[] = {{b3setup_cars_original, b3setup_cars_original_end}, {b3setup_cars_new, b3setup_cars_new_end},
                                                                       {b3setup_rooms_original, b3setup_rooms_original_end}, {b3setup_rooms_new, b3setup_rooms_new_end}};
    for (int i = 0; i < 4; ++i)
        if (SDL_Surface* s = SDL_LoadPNG_IO(SDL_IOFromConstMem(l[i].first, std::size_t(l[i].second - l[i].first)), true)) { a.pics[i] = SDL_CreateTextureFromSurface(a.ren, s); SDL_DestroySurface(s); }
}
// the two pictures of an option side by side, dimmed when it is off
void pair(App& a, float x, float y, int first, bool on) {
    for (int i = 0; i < 2; ++i) {
        const SDL_FRect r{x + float(i) * 204, y, 198, 110};
        if (!a.pics[first + i]) continue;
        SDL_SetTextureAlphaModFloat(a.pics[first + i], on ? 1.f : .35f);
        SDL_RenderTexture(a.ren, a.pics[first + i], nullptr, &r);
        const char* t = i ? "New" : "Original";
        dr::round_rect({r.x + 6, r.y + 84, a.text->width(t, 13) + 14, 20}, 5, dr::rgba(kBack, .8f));
        put(a, t, r.x + 13, r.y + 86, 13, i ? kHotLight : kInk);
    }
}
void card(float y, float h) { dr::round_rect({M, y, W - 2 * M, h}, 12, dr::rgba(kCard)); }

void SDLCALL got_disc(void* p, const char* const* files, int) { App& a = *static_cast<App*>(p); if (files && *files) { std::lock_guard l(a.dialog); a.picked_disc = *files; } }
void SDLCALL got_folder(void* p, const char* const* files, int) { App& a = *static_cast<App*>(p); if (files && *files) { std::lock_guard l(a.dialog); a.picked_folder = *files; } }

bool busy(const App& a) { return a.job && !a.job->over; }
void begin(App& a) {
    if (a.worker.joinable()) a.worker.join();
    a.job = std::make_unique<Progress>();
    a.note.clear();
    save(a);
    a.worker = std::thread([j = Job{a.list, a.disc, a.folder, a.rooms, a.cars}, p = a.job.get()] { install(j, *p); });
}
void set_disc(App& a, const fs::path& f) { a.disc = f; a.disc_error = f.empty() ? std::string() : check_disc(f); a.note.clear(); }
void set_folder(App& a, const fs::path& f) { a.folder = f; a.ready = installed(f); a.note.clear(); }

std::string amount(double b) { char s[32]; b >= 1e9 ? std::snprintf(s, sizeof s, "%.1f GB", b / 1e9) : std::snprintf(s, sizeof s, "%.0f MB", b / 1e6); return s; }
std::string minutes(double s) { return s < 90 ? "about a minute" : s < 5400 ? "about " + std::to_string(int(s / 60 + .5)) + " minutes" : "about " + std::to_string(int(s / 3600 + .5)) + " hours"; }

void page(App& a) {
    a.items = 0;
    const bool work = busy(a);
    dr::rect({0, 0, W, H}, dr::rgba(kBack));
    dr::gradient({0, 0, W, 118}, dr::rgba(0x3A1D0C), dr::rgba(0x1A1C22), dr::rgba(kBack), dr::rgba(kBack));
    put(a, "Burnout 3 RTX", M, 28, 38, kInk, true);
    put(a, "Burnout 3: Takedown, path traced. You need your own copy of the game.", M, 80, 16, kDim);

    card(130, 104);
    put(a, "1   Your disc image", M + 22, 144, 18, kInk, true);
    const bool disc_ok = !a.disc.empty() && a.disc_error.empty();
    put(a, a.disc.empty() ? "The US version (SLUS-21050) as an .iso, .bin or .chd file" : a.text->elide(b3launcher::verbatim(b3io::u8string(a.disc)), 15, 600), M + 22, 173, 15, a.disc.empty() ? kDim : kInk);
    if (!a.disc.empty()) put(a, disc_ok ? "This is the right disc." : a.disc_error, M + 22, 200, 14, disc_ok ? kGood : kBad);
    if (button(a, {W - M - 172, 158, 150, 40}, "Choose file", false, !work)) {
        static const SDL_DialogFileFilter f[] = {{"Disc images", "iso;bin;chd"}, {"All files", "*"}};
        SDL_ShowOpenFileDialog(got_disc, &a, a.win, f, 2, nullptr, false);
    }

    card(246, 78);
    put(a, "2   Where to install", M + 22, 258, 18, kInk, true);
    put(a, a.text->elide(b3launcher::verbatim(b3io::u8string(a.folder)), 15, 600), M + 22, 288, 15, kInk);
    if (button(a, {W - M - 172, 265, 150, 40}, "Choose folder", false, !work)) SDL_ShowOpenFolderDialog(got_folder, &a, a.win, nullptr, false);

    const bool choose = !a.ready || work;          // the options with their pictures; they need more room
    const float low = choose ? 116 : 0;
    card(336, 104 + low);
    put(a, a.ready ? "3   How to play" : "3   What to install", M + 22, 348, 18, kInk, true);
    if (a.ready && !work) {
        tick(a, M + 22, 386, "Full screen", "F11 switches while you play", a.fullscreen, true);
        put(a, "Picture size", M + 330, 385, 17, kInk);
        if (button(a, {M + 440, 378, 210, 36}, kSizes[a.size].name, false, true)) { a.size = (a.size + 1) % int(std::size(kSizes)); save(a); }
    } else {
        tick(a, M + 22, 382, "Remodelled vehicles", "All 107 cars, trucks and buses", a.cars, !work);
        tick(a, M + 440, 382, "Shop rooms", "Real rooms behind the shop windows", a.rooms, !work);
        pair(a, M + 22, 435, 0, a.cars);
        pair(a, M + 440, 435, 2, a.rooms);
    }

    // the state in one sentence, the bar, the button
    std::string say, more;
    unsigned c = kInk;
    double done = 0;
    if (a.job) {
        std::lock_guard l(a.job->m);
        done = a.job->done;
        if (!a.job->error.empty()) { say = a.job->error; c = kBad; }
        else {
            say = a.job->doing;
            if (a.job->speed > 0) more = amount(double(a.job->left)) + " left, " + minutes(double(a.job->left) / a.job->speed) + " (" + amount(a.job->speed) + " a second)";
        }
    }
    if (!a.note.empty()) { say = a.note; c = kInk; }
    if (say.empty()) {
        if (!a.system_error.empty()) { say = a.system_error; c = kBad; }
        else if (a.ready) { say = disc_ok ? "Everything is installed. The very first start prepares the graphics for a few minutes." : "Everything is installed. Choose your disc image to play."; }
        else say = disc_ok ? "Ready to install. This downloads about 15 GB and needs about 35 GB of space." : "Choose your disc image to begin.";
    }
    float y = choose ? 564 : 458;
    for (const std::string& l : a.text->wrap(say, 16, W - 2 * M)) { if (y > (choose ? 590 : 505)) break; put(a, l, M, y, 16, c); y += 22; }
    if (work) {
        dr::round_rect({M, 596, W - 2 * M - 160, 14}, 7, dr::rgba(kLine));
        dr::round_rect({M, 596, std::max(14.f, float(done) * (W - 2 * M - 160)), 14}, 7, dr::rgba(kHot));
        put(a, more, M, 618, 14, kDim);
        if (button(a, {W - M - 140, 582, 140, 44}, a.job->cancel ? "Stopping ..." : "Stop", false, !a.job->cancel)) a.job->cancel = true;
    } else if (a.ready) {
        if (button(a, {W / 2 - 130, 566, 260, 62}, "Play", true, disc_ok && a.system_error.empty() && !a.game)) {
            const std::string e = start_game({a.disc, a.folder, kSizes[a.size].w, kSizes[a.size].h, a.fullscreen}, &a.game);
            a.note = e.empty() ? "The game is starting. The very first start shows \"Compiling shaders\" for a few minutes." : e;
        }
        if (button(a, {W - M - 190, 576, 190, 42}, "Look for updates", false, disc_ok && !a.game)) begin(a);
    } else if (button(a, {W / 2 - 130, 612, 260, 50}, "Install", true, disc_ok && a.system_error.empty())) begin(a);
    put(a, "A fan project without any connection to the owners of Burnout. The game program comes from github.com/u0rhs/burnout3-native.", M, H - 28, 13, kDim);
}

void fit(App& a) {   // the page is W x H; the window may have any size
    int w = 0, h = 0;
    SDL_GetRenderOutputSize(a.ren, &w, &h);
    a.scale = std::max(.25f, std::min(float(w) / W, float(h) / H));
    const SDL_Rect v{int((float(w) - W * a.scale) / 2 / a.scale), int((float(h) - H * a.scale) / 2 / a.scale), int(W + .5f), int(H + .5f)};
    SDL_SetRenderScale(a.ren, a.scale, a.scale);
    SDL_SetRenderViewport(a.ren, &v);
    dr::set_renderer(a.ren, 1 / a.scale);
    a.text->set_scale(a.scale);
}
void where(App& a, float x, float y) {
    float rx = x, ry = y;
    SDL_RenderCoordinatesFromWindow(a.ren, x, y, &rx, &ry);
    a.mx = rx; a.my = ry;
}

int picture(App& a, const std::string& out, const std::string& state) {
    SDL_Surface* s = SDL_CreateSurface(int(W) * 2, int(H) * 2, SDL_PIXELFORMAT_RGBA32);
    a.ren = SDL_CreateSoftwareRenderer(s);
    load_text(a);
    load_pictures(a);
    fit(a);
    a.disc = "/games/Burnout 3 - Takedown (USA).iso";
    a.folder = "/games/burnout3-rtx";
    a.system_error.clear();
    if (state == "start") a.disc.clear();
    if (state == "busy" || state == "error") {
        a.job = std::make_unique<Progress>();
        a.job->done = .37; a.job->doing = "Downloading the remade textures (6 of 13)"; a.job->speed = 23.4e6; a.job->left = 9100000000ull;
        if (state == "error") { a.job->over = true; a.job->error = "Not enough free space in /games/burnout3-rtx: 34.8 GB are needed, 12.1 GB are free."; }
    }
    a.ready = state == "ready";
    page(a);
    SDL_RenderPresent(a.ren);
    return SDL_SaveBMP(s, out.c_str()) ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    b3io::utf8_args(argc, argv);
    App a;
    bool no_window = false;
    std::string pic, state = "start", clicks, shot;
    Job j;
    for (int i = 1; i < argc; ++i) {
        const std::string s = argv[i];
        const auto next = [&] { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (s == "--install") no_window = true;
        else if (s == "--disc") j.disc = b3io::u8path(next());
        else if (s == "--folder") j.folder = b3io::u8path(next());
        else if (s == "--list") a.list = next();
        else if (s == "--no-rooms") j.rooms = false;
        else if (s == "--no-cars") j.cars = false;
        else if (s == "--picture") pic = next();
        else if (s == "--state") state = next();
        else if (s == "--clicks") clicks = next();
        else if (s == "--shot") shot = next();
        else { std::fprintf(stderr, "burnout3-rtx: unknown option %s\n", s.c_str()); return 2; }
    }
    if (no_window) {
        j.list = a.list;
        Progress p;
        std::thread t([&] { install(j, p); });
        std::string last;
        while (true) {
            const bool over = p.over;
            { std::lock_guard l(p.m); if (p.doing != last) { last = p.doing; std::printf("%3.0f %%  %s\n", p.done * 100, last.c_str()); std::fflush(stdout); } }
            if (over) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        t.join();
        if (!p.ok) std::printf("STOPPED: %s\n", p.error.c_str());
        return p.ok ? 0 : 1;
    }
    if (!pic.empty()) return picture(a, pic, state);
    SDL_SetMainReady();
    SDL_SetAppMetadata("Burnout 3 RTX", nullptr, "burnout3-rtx");
    if (!SDL_Init(SDL_INIT_VIDEO)) { SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Burnout 3 RTX", SDL_GetError(), nullptr); return 1; }
    const float ds = std::max(1.f, SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay()));
    a.win = SDL_CreateWindow("Burnout 3 RTX", int(W * ds), int(H * ds), SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    a.ren = a.win ? SDL_CreateRenderer(a.win, nullptr) : nullptr;
    if (!a.ren) { SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Burnout 3 RTX", SDL_GetError(), nullptr); return 1; }
    SDL_SetWindowMinimumSize(a.win, 640, 467);
    SDL_SetRenderVSync(a.ren, 1);
    load_text(a);
    load_pictures(a);
    load(a);
    a.system_error = check_system();
    set_disc(a, j.disc.empty() ? a.disc : j.disc);
    set_folder(a, j.folder.empty() ? a.folder : j.folder);
    Uint64 then = SDL_GetTicks() + 500;
    while (!a.quit) {
        a.click = a.enter = false;
        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, 100)) do {
            switch (e.type) {
            case SDL_EVENT_QUIT: a.quit = true; break;
            case SDL_EVENT_MOUSE_MOTION: where(a, e.motion.x, e.motion.y); break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN: if (e.button.button == SDL_BUTTON_LEFT) { where(a, e.button.x, e.button.y); a.down = true; a.focus = -1; } break;
            case SDL_EVENT_MOUSE_BUTTON_UP: if (e.button.button == SDL_BUTTON_LEFT) { where(a, e.button.x, e.button.y); if (a.down) { a.click = true; a.cx = a.mx; a.cy = a.my; } a.down = false; } break;
            case SDL_EVENT_DROP_FILE: if (e.drop.data && !busy(a)) set_disc(a, b3io::u8path(e.drop.data)); break;   // a disc image dragged onto the window
            case SDL_EVENT_KEY_DOWN:
                if (e.key.key == SDLK_TAB && a.items) a.focus = (a.focus + ((e.key.mod & SDL_KMOD_SHIFT) ? a.items - 1 + (a.focus < 0) : 1)) % a.items;
                else if ((e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER || e.key.key == SDLK_SPACE) && !e.key.repeat) a.enter = true;
                break;
            default: break;
            }
        } while (SDL_PollEvent(&e));
        {
            std::string d, f;
            { std::lock_guard l(a.dialog); std::swap(d, a.picked_disc); std::swap(f, a.picked_folder); }
            if (!d.empty()) { set_disc(a, b3io::u8path(d)); save(a); }
            if (!f.empty()) {   // a folder that holds other things gets one of its own inside
                fs::path p = b3io::u8path(f);
                std::error_code ec;
                if (!installed(p) && !fs::exists(p / "burnout3-rtx.txt", ec) && !fs::exists(p / "download", ec) && !fs::is_empty(p, ec)) p /= "Burnout 3 RTX";
                set_folder(a, p);
                save(a);
            }
        }
        if (a.job && a.job->over && a.worker.joinable()) {
            a.worker.join();
            const bool ok = a.job->ok;
            a.ready = installed(a.folder);
            if (ok) a.job.reset();
        }
        if (a.game) {
            b3launcher::Child c{a.game};
            if (const auto code = b3launcher::poll_exit(c)) {
                a.game = 0;
                a.note = *code == 0 ? "" : "The game ended with an error (code " + std::to_string(*code) + "). Its log is " + b3io::u8string(a.folder / "game-log.txt");
            }
        }
        if (!shot.empty() && !clicks.empty() && SDL_GetTicks() > then) {   // the next click of a test, as the mouse makes it
            float x = 0, y = 0;
            int used = 0;
            if (std::sscanf(clicks.c_str(), " %f,%f%n", &x, &y, &used) == 2) {
                float wx = 0, wy = 0;
                SDL_RenderCoordinatesToWindow(a.ren, x, y, &wx, &wy);
                SDL_Event b{};
                b.type = SDL_EVENT_MOUSE_BUTTON_DOWN; b.button.button = SDL_BUTTON_LEFT; b.button.x = wx; b.button.y = wy; b.button.windowID = SDL_GetWindowID(a.win);
                SDL_PushEvent(&b);
                b.type = SDL_EVENT_MOUSE_BUTTON_UP;
                SDL_PushEvent(&b);
                clicks.erase(0, std::size_t(used));
            } else clicks.clear();
            then = SDL_GetTicks() + 700;
        }
        fit(a);
        SDL_SetRenderDrawColor(a.ren, 0x14, 0x16, 0x1A, 255);
        SDL_RenderClear(a.ren);
        page(a);
        if (!shot.empty() && clicks.empty() && !busy(a) && SDL_GetTicks() > then) {
            SDL_SetRenderViewport(a.ren, nullptr);
            if (SDL_Surface* s = SDL_RenderReadPixels(a.ren, nullptr)) SDL_SaveBMP(s, shot.c_str());
            a.quit = true;
        }
        SDL_RenderPresent(a.ren);
    }
    if (a.job) a.job->cancel = true;
    if (a.worker.joinable()) a.worker.join();
    if (a.ren) SDL_DestroyRenderer(a.ren);
    a.text.reset();
    SDL_Quit();
    return 0;
}
