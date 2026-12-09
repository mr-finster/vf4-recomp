// retrohost: a headless libretro frontend for the VF4 step 0 measurement runs.
//
// What: loads a libretro core (Flycast, built with the logging patch), gives it an off-screen
// OpenGL 3.2 core context (CGL on macOS, no window ever), feeds it inputs from a script, and
// runs a fixed number of frames. Optionally saves frames as PPM pictures and times a save state.
// Why: the brief says runs must be hidden, scripted, and each in its own data folder.
//
// Our own code. libretro.h comes from libretro-common (MIT licence).
//
// Script format, one line per span, '#' starts a comment:
//   <first frame> <last frame> <p1 buttons> <p2 buttons>
// Buttons are comma-separated from: U D L R P(unch) K(ick) G(uard) START COIN TEST SERVICE, or '-'.
// A button is held on every frame of the span (inclusive).

#include "libretro.h"

#define GL_SILENCE_DEPRECATION
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl3.h>
#include <dlfcn.h>

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct Span { long first, last; unsigned p1, p2; };

// Flycast's NAOMI mapping (libretro.cpp nao_joymap): B=button 1 (punch), A=button 2 (kick),
// Y=button 3 (guard), SELECT=coin, L3=test, R3=service.
unsigned parse_buttons(const std::string &s) {
    static const std::map<std::string, int> ids = {
        {"U", RETRO_DEVICE_ID_JOYPAD_UP},   {"D", RETRO_DEVICE_ID_JOYPAD_DOWN},
        {"L", RETRO_DEVICE_ID_JOYPAD_LEFT}, {"R", RETRO_DEVICE_ID_JOYPAD_RIGHT},
        {"P", RETRO_DEVICE_ID_JOYPAD_B},    {"K", RETRO_DEVICE_ID_JOYPAD_A},
        {"G", RETRO_DEVICE_ID_JOYPAD_Y},    {"START", RETRO_DEVICE_ID_JOYPAD_START},
        {"COIN", RETRO_DEVICE_ID_JOYPAD_SELECT}, {"TEST", RETRO_DEVICE_ID_JOYPAD_L3},
        {"SERVICE", RETRO_DEVICE_ID_JOYPAD_R3}};
    unsigned mask = 0;
    if (s == "-") return 0;
    std::stringstream ss(s);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        auto it = ids.find(tok);
        if (it == ids.end()) { fprintf(stderr, "retrohost: unknown button '%s'\n", tok.c_str()); exit(2); }
        mask |= 1u << it->second;
    }
    return mask;
}

std::vector<Span> g_script;
long g_frame = 0;
std::string g_system_dir, g_save_dir, g_shot_dir;
long g_shot_every = 0;
std::map<std::string, std::string> g_options;

// Off-screen GL: one framebuffer object the core draws into.
CGLContextObj g_cgl = nullptr;
GLuint g_fbo = 0, g_color = 0, g_depth = 0;
int g_fbw = 0, g_fbh = 0;
retro_hw_render_callback g_hw{};
void *g_gl_lib = nullptr;

unsigned held(unsigned port) {
    unsigned m = 0;
    for (auto &s : g_script)
        if (g_frame >= s.first && g_frame <= s.last) m |= port == 0 ? s.p1 : s.p2;
    return m;
}

void make_fbo(int w, int h) {
    if (w == g_fbw && h == g_fbh) return;
    if (g_fbo) { glDeleteFramebuffers(1, &g_fbo); glDeleteRenderbuffers(1, &g_color); glDeleteRenderbuffers(1, &g_depth); }
    glGenFramebuffers(1, &g_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    glGenRenderbuffers(1, &g_color);
    glBindRenderbuffer(GL_RENDERBUFFER, g_color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, g_color);
    glGenRenderbuffers(1, &g_depth);
    glBindRenderbuffer(GL_RENDERBUFFER, g_depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g_depth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "retrohost: FBO incomplete\n"); exit(3); }
    g_fbw = w; g_fbh = h;
}

void make_gl() {
    CGLPixelFormatAttribute attrs[] = {
        kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)kCGLOGLPVersion_3_2_Core,
        kCGLPFAColorSize, (CGLPixelFormatAttribute)24, kCGLPFAAlphaSize, (CGLPixelFormatAttribute)8,
        kCGLPFADepthSize, (CGLPixelFormatAttribute)24, kCGLPFAStencilSize, (CGLPixelFormatAttribute)8,
        kCGLPFAAccelerated, (CGLPixelFormatAttribute)0};
    CGLPixelFormatObj pf; GLint n;
    if (CGLChoosePixelFormat(attrs, &pf, &n) || !pf) { fprintf(stderr, "retrohost: no GL pixel format\n"); exit(3); }
    CGLCreateContext(pf, nullptr, &g_cgl);
    CGLDestroyPixelFormat(pf);
    CGLSetCurrentContext(g_cgl);
    g_gl_lib = dlopen("/System/Library/Frameworks/OpenGL.framework/OpenGL", RTLD_LAZY);
    make_fbo(640, 480);
}

uintptr_t cb_get_fb() { return g_fbo; }
retro_proc_address_t cb_get_proc(const char *sym) { return (retro_proc_address_t)dlsym(g_gl_lib, sym); }

void cb_log(enum retro_log_level level, const char *fmt, ...) {
    if (level < RETRO_LOG_WARN && !getenv("RETROHOST_VERBOSE")) return;
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
}

bool cb_env(unsigned cmd, void *data) {
    switch (cmd & 0xffff) {
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: *(const char **)data = g_system_dir.c_str(); return true;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *(const char **)data = g_save_dir.c_str(); return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: ((retro_log_callback *)data)->log = cb_log; return true;
    case RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER: *(unsigned *)data = RETRO_HW_CONTEXT_OPENGL_CORE; return true;
    case RETRO_ENVIRONMENT_SET_HW_RENDER: {
        auto *hw = (retro_hw_render_callback *)data;
        if (hw->context_type != RETRO_HW_CONTEXT_OPENGL_CORE) return false;
        hw->get_current_framebuffer = cb_get_fb;
        hw->get_proc_address = cb_get_proc;
        g_hw = *hw;
        return true;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        auto *v = (retro_variable *)data;
        auto it = g_options.find(v->key);
        if (it == g_options.end()) return false;   // core uses its default
        v->value = it->second.c_str();
        return true;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *(bool *)data = false; return true;
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION: *(unsigned *)data = 0; return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: return *(retro_pixel_format *)data == RETRO_PIXEL_FORMAT_XRGB8888;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE: *(bool *)data = true; return true;
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS: return true;
    default: return false;
    }
}

void write_ppm(long frame, int w, int h) {
    std::vector<unsigned char> px((size_t)w * h * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    char name[512];
    snprintf(name, sizeof name, "%s/f%06ld.ppm", g_shot_dir.c_str(), frame);
    FILE *f = fopen(name, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = h - 1; y >= 0; y--)                      // GL rows are bottom-up
        for (int x = 0; x < w; x++) fwrite(&px[((size_t)y * w + x) * 4], 1, 3, f);
    fclose(f);
}

void cb_video(const void *data, unsigned w, unsigned h, size_t) {
    if (data == RETRO_HW_FRAME_BUFFER_VALID && g_shot_every && g_frame % g_shot_every == 0) write_ppm(g_frame, (int)w, (int)h);
}
void cb_audio(int16_t, int16_t) {}
size_t cb_audio_batch(const int16_t *, size_t frames) { return frames; }
void cb_poll() {}
int16_t cb_input(unsigned port, unsigned device, unsigned, unsigned id) {
    if (device != RETRO_DEVICE_JOYPAD || port > 1) return 0;
    unsigned m = held(port);
    if (id == RETRO_DEVICE_ID_JOYPAD_MASK) return (int16_t)m;
    return (m >> id) & 1;
}

template <class T> T sym(void *lib, const char *name) {
    void *p = dlsym(lib, name);
    if (!p) { fprintf(stderr, "retrohost: core lacks %s\n", name); exit(2); }
    return (T)p;
}

void usage() {
    fprintf(stderr,
        "usage: retrohost --core flycast_libretro.dylib --game vf4evoct.zip --data RUNDIR\n"
        "                 [--frames N] [--script FILE] [--shot-every N] [--state-test]\n"
        "                 [--poke OFF=VALUE@FRAME]   (a main RAM word, hex offset, from that frame on)\n"
        "                 [--state-diff FILE]   (needs VF4STATE_MAP=FILE2 for the patched core)\n"
        "                 [--opt key=value]...\n"
        "RUNDIR gets system/, save/ and shots/. The BIOS zip must sit next to the game zip.\n");
    exit(2);
}

} // namespace

int main(int argc, char **argv) {
    std::string core, game, data;
    long frames = 600;
    bool state_test = false;
    std::string state_diff;
    // --poke OFF=VALUE@FRAME: a 32-bit word of main RAM (hex offset) written before each retro_run from that frame on
    // (a stage forced, as vf4shot's VF4_STAGE: the reference shown a stage the attract never reaches)
    struct Poke { unsigned long off; uint32_t value; long from; };
    std::vector<Poke> pokes;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) usage(); return argv[++i]; };
        if (a == "--core") core = next();
        else if (a == "--game") game = next();
        else if (a == "--data") data = next();
        else if (a == "--frames") frames = atol(next().c_str());
        else if (a == "--shot-every") g_shot_every = atol(next().c_str());
        else if (a == "--state-test") state_test = true;
        else if (a == "--state-diff") state_diff = next();
        else if (a == "--poke") { Poke pk{}; if (sscanf(next().c_str(), "%lx=%u@%ld", &pk.off, &pk.value, &pk.from) != 3) usage(); pokes.push_back(pk); }
        else if (a == "--opt") { auto kv = next(); auto eq = kv.find('='); if (eq == std::string::npos) usage(); g_options[kv.substr(0, eq)] = kv.substr(eq + 1); }
        else if (a == "--script") {
            std::ifstream in(next());
            std::string line;
            while (std::getline(in, line)) {
                if (auto c = line.find('#'); c != std::string::npos) line.resize(c);
                std::stringstream ss(line);
                Span s{}; std::string b1, b2;
                if (!(ss >> s.first >> s.last >> b1 >> b2)) continue;
                s.p1 = parse_buttons(b1); s.p2 = parse_buttons(b2);
                g_script.push_back(s);
            }
        } else usage();
    }
    if (core.empty() || game.empty() || data.empty()) usage();

    // Each run in its own data folder, so no run sees another's saves or NVRAM.
    g_system_dir = data + "/system"; g_save_dir = data + "/save"; g_shot_dir = data + "/shots";
    std::string mk = "mkdir -p '" + g_system_dir + "/dc' '" + g_save_dir + "' '" + g_shot_dir + "'";
    if (system(mk.c_str()) != 0) return 3;

    // Measurement defaults: no render thread (keeps frames in step with the CPU).
    g_options.emplace("reicast_threaded_rendering", "disabled");
    g_options.emplace("reicast_internal_resolution", "640x480");

    make_gl();

    void *lib = dlopen(core.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib) { fprintf(stderr, "retrohost: %s\n", dlerror()); return 2; }
    sym<void (*)(retro_environment_t)>(lib, "retro_set_environment")(cb_env);
    sym<void (*)(retro_video_refresh_t)>(lib, "retro_set_video_refresh")(cb_video);
    sym<void (*)(retro_audio_sample_t)>(lib, "retro_set_audio_sample")(cb_audio);
    sym<void (*)(retro_audio_sample_batch_t)>(lib, "retro_set_audio_sample_batch")(cb_audio_batch);
    sym<void (*)(retro_input_poll_t)>(lib, "retro_set_input_poll")(cb_poll);
    sym<void (*)(retro_input_state_t)>(lib, "retro_set_input_state")(cb_input);
    sym<void (*)()>(lib, "retro_init")();

    retro_game_info gi{game.c_str(), nullptr, 0, nullptr};
    if (!sym<bool (*)(const retro_game_info *)>(lib, "retro_load_game")(&gi)) { fprintf(stderr, "retrohost: load failed\n"); return 4; }
    if (g_hw.context_reset) g_hw.context_reset();

    retro_system_av_info av{};
    sym<void (*)(retro_system_av_info *)>(lib, "retro_get_system_av_info")(&av);
    make_fbo((int)av.geometry.max_width, (int)av.geometry.max_height);

    auto run = sym<void (*)()>(lib, "retro_run");
    auto t0 = std::chrono::steady_clock::now();
    if (state_diff.empty()) {
        auto ram_of = sym<void *(*)(unsigned)>(lib, "retro_get_memory_data");
        auto ram_size = sym<size_t (*)(unsigned)>(lib, "retro_get_memory_size");
        for (g_frame = 0; g_frame < frames; g_frame++) {
            if (!pokes.empty()) {
                uint8_t *ram = (uint8_t *)ram_of(2);   // (RETRO_MEMORY_SYSTEM_RAM: main RAM)
                const size_t n = ram_size(2);
                for (const Poke &pk : pokes)
                    if (ram && g_frame >= pk.from && pk.off + 4 <= n) memcpy(ram + pk.off, &pk.value, 4);
            }
            run();
        }
    } else {
        // Rollback sizing: save after every frame and count what changed since the frame before,
        // per 4 KB page of each big memory and per byte of everything else. The patched core
        // writes the offset of each part of the state to $VF4STATE_MAP on its second save.
        auto size = sym<size_t (*)()>(lib, "retro_serialize_size")();
        auto save = sym<bool (*)(void *, size_t)>(lib, "retro_serialize");
        std::vector<unsigned char> prev(size), cur(size);
        save(prev.data(), size); save(cur.data(), size);
        const char *mapPath = getenv("VF4STATE_MAP");
        struct Reg { std::string name; size_t lo, hi; };
        std::vector<Reg> regs;   // the four big memories
        if (mapPath) {
            // Lines are "offset name" or "offset after name"; the big memories are "RAM", "VRAM",
            // "ARAM" and "ELANRAM", in save order.
            std::ifstream in(mapPath);
            std::string line;
            while (std::getline(in, line)) {
                std::stringstream ss(line);
                size_t off; std::string w1, w2;
                ss >> off >> w1 >> w2;
                if (w1 == "RAM" || w1 == "VRAM" || w1 == "ARAM" || w1 == "ELANRAM") regs.push_back({w1, off, off});
                if (w1 == "after") for (auto& r : regs) if (r.name == w2) r.hi = off;
            }
        }
        if (regs.size() != 4) { fprintf(stderr, "retrohost: no state map (set VF4STATE_MAP)\n"); return 5; }
        FILE *out = fopen(state_diff.c_str(), "w");
        fprintf(out, "# state %zu bytes;", size);
        size_t big = 0;
        for (auto& r : regs) { fprintf(out, " %s %zu-%zu;", r.name.c_str(), r.lo, r.hi); big += r.hi - r.lo; }
        fprintf(out, " other %zu bytes\n# frame", size - big);
        for (auto& r : regs) fprintf(out, " %s_pages", r.name.c_str());
        fprintf(out, " other_bytes_changed save_ms\n");
        const size_t PAGE = 4096;
        for (g_frame = 0; g_frame < frames; g_frame++) {
            run();
            std::swap(prev, cur);
            auto a = std::chrono::steady_clock::now();
            save(cur.data(), size);
            double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count();
            fprintf(out, "%ld", g_frame);
            size_t pos = 0, other = 0;
            for (auto& r : regs) {
                for (size_t i = pos; i < r.lo; i++) other += prev[i] != cur[i];
                long pages = 0;
                for (size_t p = r.lo; p < r.hi; p += PAGE)
                    pages += memcmp(&prev[p], &cur[p], std::min(PAGE, r.hi - p)) != 0;
                fprintf(out, " %ld", pages);
                pos = r.hi;
            }
            for (size_t i = pos; i < size; i++) other += prev[i] != cur[i];
            fprintf(out, " %zu %.2f\n", other, ms);
        }
        fclose(out);
    }
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printf("retrohost: %ld frames in %.2f s (%.1f fps)\n", frames, secs, frames / secs);

    if (state_test) {
        // Netplay needs save and load in a few ms: time both, 20 times each.
        auto size = sym<size_t (*)()>(lib, "retro_serialize_size")();
        auto save = sym<bool (*)(void *, size_t)>(lib, "retro_serialize");
        auto load = sym<bool (*)(const void *, size_t)>(lib, "retro_unserialize");
        std::vector<unsigned char> buf(size);
        double ts = 0, tl = 0; bool ok = true;
        for (int i = 0; i < 20; i++) {
            auto a = std::chrono::steady_clock::now(); ok &= save(buf.data(), size);
            auto b = std::chrono::steady_clock::now(); ok &= load(buf.data(), size);
            auto c = std::chrono::steady_clock::now();
            ts += std::chrono::duration<double, std::milli>(b - a).count();
            tl += std::chrono::duration<double, std::milli>(c - b).count();
        }
        printf("retrohost: state %zu bytes, save %.2f ms, load %.2f ms (mean of 20), ok=%d\n", size, ts / 20, tl / 20, ok);
    }

    sym<void (*)()>(lib, "retro_unload_game")();
    sym<void (*)()>(lib, "retro_deinit")();
    return 0;
}
